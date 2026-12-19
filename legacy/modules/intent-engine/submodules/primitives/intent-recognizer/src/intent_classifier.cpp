#include "intent-recognizer/intent_classifier.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <utility>

namespace simulacrum::intent {

namespace {
constexpr uint32_t kProtoMagic   = 0x534D4950u; // "SMIP"
constexpr uint32_t kProtoVersion = 4;
constexpr uint32_t kMaxIntents   = 100000;
constexpr uint32_t kMaxKeyLen    = 4096;
constexpr uint32_t kMaxDim       = 65536;

void write_u32(std::ostream& o, uint32_t v) {
    o.write(reinterpret_cast<const char*>(&v), sizeof(v));
}
bool read_u32(std::istream& i, uint32_t& v) {
    i.read(reinterpret_cast<char*>(&v), sizeof(v));
    return static_cast<bool>(i);
}
void write_str(std::ostream& o, const std::string& s) {
    write_u32(o, static_cast<uint32_t>(s.size()));
    o.write(s.data(), static_cast<std::streamsize>(s.size()));
}
bool read_str(std::istream& i, std::string& s, uint32_t max_len) {
    uint32_t len = 0;
    if (!read_u32(i, len) || len > max_len) return false;
    s.resize(len);
    if (len > 0) i.read(&s[0], len);
    return static_cast<bool>(i);
}

uint64_t definitions_fingerprint(const IntentDefinitionSet& defs) {
    uint64_t hash = 14695981039346656037ull;
    auto add_bytes = [&hash](const std::string& s) {
        for (unsigned char c : s) {
            hash ^= c;
            hash *= 1099511628211ull;
        }
        hash ^= 0xffu;
        hash *= 1099511628211ull;
    };
    add_bytes(defs.calibration.centering ? "c1" : "c0");
    for (const auto& b : defs.calibration.background_examples) add_bytes(b);
    for (const auto& def : defs.intents) {
        if (!def.has_text()) continue;
        add_bytes(def.key);
        for (const auto& ex : def.examples) add_bytes(ex);
        add_bytes("--neg--");
        for (const auto& neg : def.negative_examples) add_bytes(neg);
    }
    return hash;
}

std::vector<float> average_and_normalize(const std::vector<std::vector<float>>& vecs) {
    std::vector<float> proto;
    size_t valid = 0;
    for (const auto& e : vecs) {
        if (e.empty()) continue;
        if (proto.empty()) proto.assign(e.size(), 0.0f);
        if (e.size() != proto.size()) continue;
        for (size_t i = 0; i < e.size(); ++i) proto[i] += e[i];
        ++valid;
    }
    if (valid == 0 || proto.empty()) return {};
    float norm = 0.0f;
    for (float& v : proto) { v /= static_cast<float>(valid); norm += v * v; }
    norm = std::sqrt(norm);
    if (norm <= 1e-10f) return {};
    for (float& v : proto) v /= norm;
    return proto;
}

std::vector<float> subtract_and_normalize(const std::vector<float>& v,
                                          const std::vector<float>& center) {
    if (center.empty() || v.size() != center.size()) return v;
    std::vector<float> out(v.size());
    float norm = 0.0f;
    for (size_t i = 0; i < v.size(); ++i) {
        out[i] = v[i] - center[i];
        norm += out[i] * out[i];
    }
    norm = std::sqrt(norm);
    if (norm <= 1e-6f) return v;
    for (float& x : out) x /= norm;
    return out;
}
} // namespace

IntentClassifier::IntentClassifier(EmbeddingAdapter::Ptr adapter,
                                   std::shared_ptr<const IntentDefinitionSet> defs)
    : adapter_(std::move(adapter)), defs_(std::move(defs)) {
    if (!defs_) throw std::invalid_argument("IntentDefinitionSet tidak boleh null");
}

bool IntentClassifier::build_prototypes(std::string* error_out) {
    prototypes_.clear();
    centered_prototypes_.clear();
    negative_prototypes_.clear();
    center_vector_.clear();

    size_t text_intents = 0;
    for (const auto& def : defs_->intents)
        if (def.has_text()) ++text_intents;
    if (text_intents == 0) return true; // state-only: tidak butuh adapter

    if (!adapter_ || !adapter_->ready()) {
        if (error_out) *error_out = "embedding adapter belum siap";
        return false;
    }

    std::vector<std::vector<float>> raw_neg_pool;
    size_t built = 0;
    for (const auto& def : defs_->intents) {
        if (!def.has_text()) continue;
        auto embeddings = adapter_->embed_batch(def.examples);
        auto proto = average_and_normalize(embeddings);
        if (proto.empty()) continue;
        prototypes_[def.key] = std::move(proto);
        ++built;

        if (!def.negative_examples.empty()) {
            auto neg_embs = adapter_->embed_batch(def.negative_examples);
            auto neg_proto = average_and_normalize(neg_embs);
            if (!neg_proto.empty()) negative_prototypes_[def.key] = std::move(neg_proto);
        }
    }

    if (built == 0) {
        if (error_out) *error_out = "semua prototype gagal dibangun (embedding gagal?)";
        return false;
    }
    if (built < text_intents && error_out) {
        *error_out = "sebagian prototype gagal: " + std::to_string(built) + "/" +
                     std::to_string(text_intents);
    }

    if (defs_->calibration.centering) {
        std::vector<std::vector<float>> mu_pool;
        for (const auto& [k, p] : prototypes_) { (void)k; mu_pool.push_back(p); }
        if (!defs_->calibration.background_examples.empty()) {
            auto bg_embs = adapter_->embed_batch(defs_->calibration.background_examples);
            for (const auto& b : bg_embs) {
                if (!b.empty()) mu_pool.push_back(b);
            }
        }
        if (mu_pool.size() >= 2 && !mu_pool[0].empty()) {
            const size_t dim = mu_pool[0].size();
            std::vector<float> mu(dim, 0.0f);
            size_t cnt = 0;
            for (const auto& v : mu_pool) {
                if (v.size() != dim) continue;
                for (size_t i = 0; i < dim; ++i) mu[i] += v[i];
                ++cnt;
            }
            if (cnt >= 2) {
                for (float& x : mu) x /= static_cast<float>(cnt);
                center_vector_ = std::move(mu);
            }
        }
        for (const auto& [k, p] : prototypes_) {
            centered_prototypes_[k] = subtract_and_normalize(p, center_vector_);
        }
        for (auto& [k, np] : negative_prototypes_) {
            np = subtract_and_normalize(np, center_vector_);
        }
    }

    return true;
}

std::vector<IntentMatch> IntentClassifier::classify(const std::string& text, int top_k) const {
    if (text.empty()) return {};
    ClauseInfo c;
    c.index = 0;
    c.raw_text = text;
    c.clean_text = text;
    c.is_full_text = true;
    return classify_clauses({c}, top_k).matches;
}

IntentClassifier::ClassificationOutput IntentClassifier::classify_clauses(
        const std::vector<ClauseInfo>& clauses, int top_k) const {
    ClassificationOutput out;
    if (clauses.empty() || prototypes_.empty() || !adapter_ || !adapter_->ready()) return out;

    std::vector<std::string> texts;
    texts.reserve(clauses.size());
    for (const auto& c : clauses) {
        texts.push_back(c.clean_text.empty() ? c.raw_text : c.clean_text);
    }
    auto embeddings = adapter_->embed_batch(texts);
    if (embeddings.size() != texts.size()) return out;

    bool any_valid = false;
    std::vector<std::vector<float>> centered_queries(embeddings.size());
    for (size_t i = 0; i < embeddings.size(); ++i) {
        if (!embeddings[i].empty()) {
            any_valid = true;
            centered_queries[i] = subtract_and_normalize(embeddings[i], center_vector_);
        }
    }
    if (!any_valid) return out;

    const bool use_center = !center_vector_.empty();

    // [Attention Antar-Klausa] Hanya antar-unit klausa (bukan full_text gabungan)
    out.clause_attentions.resize(clauses.size());
    std::vector<std::vector<float>> attended_queries(embeddings.size());
    for (size_t i = 0; i < embeddings.size(); ++i) {
        attended_queries[i] = use_center ? centered_queries[i] : embeddings[i];
    }

    if (defs_->clause_attention.enabled) {
        std::vector<size_t> unit_indices;
        unit_indices.reserve(clauses.size());
        const bool skip_full = (clauses.size() > 1 && clauses[0].is_full_text);
        for (size_t i = 0; i < clauses.size(); ++i) {
            if (skip_full && i == 0) continue;
            if (!attended_queries[i].empty()) unit_indices.push_back(i);
        }
        if (unit_indices.size() >= 2) {
            const auto& acfg = defs_->clause_attention;
            std::vector<std::vector<float>> next_queries = attended_queries;
            for (size_t a : unit_indices) {
                struct Cand { size_t b; float sim; float exp_w; };
                std::vector<Cand> cands;
                float max_sim = -2.0f;
                for (size_t b : unit_indices) {
                    if (a == b) continue;
                    const float sim = cosine(attended_queries[a], attended_queries[b]);
                    if (sim >= acfg.min_similarity) {
                        cands.push_back({b, sim, 0.0f});
                        if (sim > max_sim) max_sim = sim;
                    }
                }
                if (cands.empty()) continue;
                float sum_exp = 0.0f;
                for (auto& c : cands) {
                    c.exp_w = std::exp((c.sim - max_sim) / acfg.temperature);
                    sum_exp += c.exp_w;
                }
                if (sum_exp <= 1e-12f) continue;
                const size_t dim = attended_queries[a].size();
                std::vector<float> mixed(dim, 0.0f);
                const float w_self  = acfg.self_weight;
                const float w_other = 1.0f - w_self;
                for (size_t d = 0; d < dim; ++d) mixed[d] = w_self * attended_queries[a][d];
                for (const auto& c : cands) {
                    const float w = c.exp_w / sum_exp;
                    out.clause_attentions[a].push_back({clauses[c.b].index, c.sim, w});
                    for (size_t d = 0; d < dim; ++d) {
                        mixed[d] += (w_other * w) * attended_queries[c.b][d];
                    }
                }
                float norm = 0.0f;
                for (float x : mixed) norm += x * x;
                norm = std::sqrt(norm);
                if (norm > 1e-10f) {
                    for (float& x : mixed) x /= norm;
                    next_queries[a] = std::move(mixed);
                }
            }
            attended_queries = std::move(next_queries);
        }
    }

    for (const auto& def : defs_->intents) {
        if (!def.has_text()) continue;
        auto it = prototypes_.find(def.key);
        if (it == prototypes_.end()) continue;
        auto cit = use_center ? centered_prototypes_.find(def.key) : prototypes_.end();
        const auto& pos_vec = (use_center && cit != centered_prototypes_.end())
                                  ? cit->second
                                  : it->second;
        auto nit = negative_prototypes_.find(def.key);

        std::vector<float> cscores(clauses.size(), 0.0f);
        std::vector<float> rscores(clauses.size(), 0.0f);
        float best_cal = -2.0f;
        float best_raw = 0.0f;
        int   best_idx = -1;

        for (size_t c = 0; c < clauses.size(); ++c) {
            if (embeddings[c].empty()) continue;
            const float raw_s = cosine(embeddings[c], it->second);
            const float pos_s = (use_center || defs_->clause_attention.enabled)
                                    ? cosine(attended_queries[c], pos_vec)
                                    : raw_s;
            const float neg_s = (nit != negative_prototypes_.end())
                                    ? std::max(0.0f, cosine(attended_queries[c], nit->second))
                                    : 0.0f;
            const float cal_s = pos_s - neg_s;
            cscores[c] = cal_s;
            rscores[c] = raw_s;
            if (best_idx < 0 || cal_s > best_cal + 1e-5f ||
                (std::abs(cal_s - best_cal) <= 1e-5f && !clauses[c].is_full_text && clauses[best_idx].is_full_text)) {
                best_cal = cal_s;
                best_raw = raw_s;
                best_idx = static_cast<int>(c);
            }
        }
        if (best_idx < 0) continue;

        IntentMatch m;
        m.key            = def.key;
        m.raw_score      = best_raw;
        m.base_score     = best_cal;
        m.score          = best_cal;
        m.threshold      = def.threshold;
        m.accepted       = m.score >= def.threshold;
        m.source         = IntentSource::Text;
        m.role           = def.role;
        m.matched_clause = static_cast<int>(clauses[best_idx].index);
        m.metadata       = def.metadata;
        out.per_clause_scores[def.key]     = std::move(cscores);
        out.per_clause_raw_scores[def.key] = std::move(rscores);
        out.matches.push_back(std::move(m));
    }

    std::sort(out.matches.begin(), out.matches.end(),
              [](const IntentMatch& a, const IntentMatch& b) { return a.score > b.score; });
    if (top_k > 0 && static_cast<int>(out.matches.size()) > top_k) out.matches.resize(top_k);
    return out;
}

float IntentClassifier::cosine(const std::vector<float>& a, const std::vector<float>& b) {
    if (a.empty() || a.size() != b.size()) return 0.0f;
    float dot = 0.0f, na = 0.0f, nb = 0.0f;
    for (size_t i = 0; i < a.size(); ++i) {
        dot += a[i] * b[i];
        na  += a[i] * a[i];
        nb  += b[i] * b[i];
    }
    const float denom = std::sqrt(na) * std::sqrt(nb);
    return denom > 1e-12f ? dot / denom : 0.0f;
}

// =============================================================================
// PERSISTENSI — fingerprint identitas embedding wajib cocok
// =============================================================================
bool IntentClassifier::save_prototypes(const std::string& path) const {
    if (!adapter_ || !adapter_->ready()) return false;

    const auto suffix = std::to_string(
        std::chrono::steady_clock::now().time_since_epoch().count());
    const std::filesystem::path target_path(path);
    const std::filesystem::path temp_path(path + ".tmp." + suffix);

    std::error_code ec;
    if (!target_path.parent_path().empty()) {
        std::filesystem::create_directories(target_path.parent_path(), ec);
        if (ec) return false;
    }

    std::ofstream out(temp_path, std::ios::binary | std::ios::trunc);
    if (!out) return false;

    write_u32(out, kProtoMagic);
    write_u32(out, kProtoVersion);
    write_str(out, adapter_->identity_fingerprint());
    const uint64_t defs_hash = definitions_fingerprint(*defs_);
    out.write(reinterpret_cast<const char*>(&defs_hash), sizeof(defs_hash));

    auto write_vec_map = [&](const std::unordered_map<std::string, std::vector<float>>& mp) {
        write_u32(out, static_cast<uint32_t>(mp.size()));
        for (const auto& [key, proto] : mp) {
            write_str(out, key);
            write_u32(out, static_cast<uint32_t>(proto.size()));
            out.write(reinterpret_cast<const char*>(proto.data()),
                      static_cast<std::streamsize>(proto.size() * sizeof(float)));
        }
    };

    write_u32(out, static_cast<uint32_t>(center_vector_.size()));
    if (!center_vector_.empty()) {
        out.write(reinterpret_cast<const char*>(center_vector_.data()),
                  static_cast<std::streamsize>(center_vector_.size() * sizeof(float)));
    }
    write_vec_map(prototypes_);
    write_vec_map(centered_prototypes_);
    write_vec_map(negative_prototypes_);
    out.flush();
    const bool ok = static_cast<bool>(out);
    out.close();
    if (!ok) {
        std::filesystem::remove(temp_path, ec);
        return false;
    }

    std::filesystem::rename(temp_path, target_path, ec);
    if (ec) {
        std::filesystem::remove(temp_path, ec);
        return false;
    }
    return true;
}

bool IntentClassifier::load_prototypes(const std::string& path) {
    if (!adapter_ || !adapter_->ready()) return false;
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;

    uint32_t magic = 0, version = 0, count = 0;
    std::string fingerprint;
    uint64_t defs_hash = 0;
    uint32_t center_dim = 0;
    if (!read_u32(in, magic) || magic != kProtoMagic ||
        !read_u32(in, version) || version != kProtoVersion ||
        !read_str(in, fingerprint, kMaxKeyLen) ||
        fingerprint != adapter_->identity_fingerprint() ||
        !in.read(reinterpret_cast<char*>(&defs_hash), sizeof(defs_hash)) ||
        defs_hash != definitions_fingerprint(*defs_) ||
        !read_u32(in, center_dim) || center_dim > kMaxDim) {
        return false;
    }

    const int expected_dim = adapter_->dimension();
    if (center_dim > 0 && expected_dim > 0 && center_dim != static_cast<uint32_t>(expected_dim)) {
        return false;
    }
    std::vector<float> loaded_center(center_dim);
    if (center_dim > 0) {
        in.read(reinterpret_cast<char*>(loaded_center.data()),
                static_cast<std::streamsize>(center_dim * sizeof(float)));
        if (!in) return false;
        for (float v : loaded_center) {
            if (!std::isfinite(v)) return false;
        }
    }

    auto read_vec_map = [&](std::unordered_map<std::string, std::vector<float>>& dest) -> bool {
        if (!read_u32(in, count) || count > kMaxIntents) return false;
        for (uint32_t i = 0; i < count; ++i) {
            std::string key;
            uint32_t dim = 0;
            if (!read_str(in, key, kMaxKeyLen) || key.empty() ||
                !read_u32(in, dim) || dim == 0 || dim > kMaxDim ||
                (expected_dim > 0 && dim != static_cast<uint32_t>(expected_dim)) ||
                !defs_->find(key)) {
                return false;
            }
            std::vector<float> proto(dim);
            in.read(reinterpret_cast<char*>(proto.data()),
                    static_cast<std::streamsize>(dim * sizeof(float)));
            if (!in) return false;
            for (float v : proto) {
                if (!std::isfinite(v)) return false;
            }
            dest.emplace(std::move(key), std::move(proto));
        }
        return true;
    };

    std::unordered_map<std::string, std::vector<float>> loaded_raw, loaded_cen, loaded_neg;
    if (!read_vec_map(loaded_raw) || !read_vec_map(loaded_cen) || !read_vec_map(loaded_neg)) {
        return false;
    }
    if (in.peek() != std::char_traits<char>::eof()) return false;

    center_vector_       = std::move(loaded_center);
    prototypes_          = std::move(loaded_raw);
    centered_prototypes_ = std::move(loaded_cen);
    negative_prototypes_ = std::move(loaded_neg);
    return true;
}

} // namespace simulacrum::intent