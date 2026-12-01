#include "runtime/model.hpp"
#include "runtime/backend.hpp"
#include <sys/stat.h>
#include <stdexcept>

namespace agent::runtime {

std::shared_ptr<LlamaModel> LlamaModel::load_from_file(const ModelConfig& config) {
    LlamaBackend::initialize();

    struct stat st {};
    if (stat(config.model_path.c_str(), &st) != 0 || st.st_size < 0) {
        throw std::runtime_error("Berkas model tidak ditemukan atau tidak valid: " + config.model_path);
    }

    llama_model_params mparams = llama_model_default_params();

    // Basic
    mparams.n_gpu_layers  = config.n_gpu_layers;
    mparams.check_tensors = config.check_tensors;
    mparams.load_mode     = static_cast<llama_load_mode>(config.load_mode);

    // ✅ FIX BUG #2: use_extra_bufts sekarang configurable!
    mparams.use_extra_bufts = config.use_extra_bufts;

    // Multi-GPU
    mparams.split_mode = static_cast<llama_split_mode>(config.split_mode);
    mparams.main_gpu   = config.main_gpu;
    if (!config.tensor_split.empty()) {
        mparams.tensor_split = config.tensor_split.data();
    }

    // Lazy mode
    mparams.lazy_mode = static_cast<llama_lazy_mode>(config.lazy_mode);

    // Advanced flags
    mparams.vocab_only = config.vocab_only;
    mparams.no_host    = config.no_host;
    mparams.no_alloc   = config.no_alloc;
    mparams.load_mtp   = config.load_mtp;

    llama_model* raw_model = llama_model_load_from_file(config.model_path.c_str(), mparams);
    if (!raw_model) {
        throw std::runtime_error("llama_model_load_from_file gagal untuk: " + config.model_path);
    }

    return std::shared_ptr<LlamaModel>(
        new LlamaModel(raw_model, config, static_cast<uint64_t>(st.st_size), static_cast<int64_t>(st.st_mtime))
    );
}

LlamaModel::LlamaModel(llama_model* model, ModelConfig config, uint64_t size, int64_t mtime)
    : model_(model), config_(std::move(config)), file_size_(size), mtime_(mtime) {
    vocab_ = llama_model_get_vocab(model_);
    if (!vocab_) {
        llama_model_free(model_);
        throw std::runtime_error("Gagal mendapatkan vocabulary dari model");
    }
    tmpls_ = common_chat_templates_ptr(common_chat_templates_init(model_, ""));
    if (!tmpls_) {
        llama_model_free(model_);
        throw std::runtime_error("Gagal menginisialisasi chat template dari model");
    }
}

LlamaModel::~LlamaModel() {
    if (model_) llama_model_free(model_);
}

std::vector<llama_token> LlamaModel::tokenize(const std::string& text, bool add_bos, bool parse_special) const {
    // ⚡ PERBAIKAN: Almanakan satu panggilan llama_tokenize (bukan 2x).
    // Panggilan pertama cuma untuk jumlah; yang kedua melakukan work — ini boros I/O.
    std::vector<llama_token> tokens(text.size() + 4); // estimasi aman, token later resized
    int n = llama_tokenize(vocab_, text.c_str(), static_cast<int32_t>(text.size()),
                            tokens.data(), static_cast<int32_t>(tokens.size()), add_bos, parse_special);
    if (n < 0) return {};
    tokens.resize(n);
    return tokens;
}

std::string LlamaModel::token_to_piece(llama_token token) const {
    char piece[256];
    int n = llama_token_to_piece(vocab_, token, piece, sizeof(piece), 0, true);
    if (n > 0) return std::string(piece, n);
    return "";
}

bool LlamaModel::is_eog(llama_token token) const {
    return llama_vocab_is_eog(vocab_, token);
}

// UBAH: apply_template() sekarang data-driven dari ChatTemplateConfig
common_chat_params LlamaModel::apply_template(const std::vector<common_chat_msg>& messages,
                                              const std::vector<common_chat_tool>& tools,
                                              const ChatTemplateConfig& tmpl_cfg,
                                              bool add_generation_prompt) const {
    common_chat_templates_inputs inputs;
    inputs.messages              = messages;
    inputs.tools                 = tools;
    inputs.add_generation_prompt = add_generation_prompt;

    // ✅ FIX: configurable (sebelumnya hardcoded false)
    inputs.enable_thinking = tmpl_cfg.enable_thinking;

    // ✅ FIX: configurable (sebelumnya hardcoded DEEPSEEK)
    if (tmpl_cfg.reasoning_format == "deepseek") {
        inputs.reasoning_format = COMMON_REASONING_FORMAT_DEEPSEEK;
    } else if (tmpl_cfg.reasoning_format == "none" || tmpl_cfg.reasoning_format.empty()) {
        inputs.reasoning_format = COMMON_REASONING_FORMAT_NONE;
    }
    // Tambah mapping lain di masa depan (qwen, llama3, dll)

    return common_chat_templates_apply(tmpls_.get(), inputs);
}

} // namespace agent::runtime