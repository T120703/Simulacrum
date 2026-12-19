#pragma once

#include "consilium/intentio/recognizer/embedding_adapter.hpp"
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <vector>

namespace simulacrum::memoria { class MemoriaStore; }
namespace simulacrum::consilium::runtime {

// Store must outlive the retriever. A pack must be bound to a concrete template
// in the already-open store; the template's sector is that pack's dedicated sector.
class MemoriaIntentRetriever final : public intentio::IIntentRetriever {
public:
    MemoriaIntentRetriever(memoria::MemoriaStore& store,
                           std::map<std::string, std::string> pack_templates);
    void upsert_group(const intentio::IntentPackConfig& config,
                      const std::vector<intentio::IntentRecord>& records) override;
    void remove_group(const std::string& pack_id) override;
    void pin_group(const std::string& pack_id) override;
    void unpin_group(const std::string& pack_id) override;
    std::vector<intentio::IntentMatch> search(const intentio::SearchRequest& request) const override;
    bool ready() const override;
    void invalidate_cache() override;
    void check_budget(const std::string&,size_t) const override;
    void protect_group(const std::string&) override;
private:
    memoria::MemoriaStore& store_;
    std::map<std::string, std::string> pack_templates_;
    mutable std::mutex mutex_;
    std::set<std::string> protected_;
};

} // namespace simulacrum::consilium::runtime
