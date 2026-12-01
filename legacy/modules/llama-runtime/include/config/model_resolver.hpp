#pragma once
#include <string>
#include <filesystem>

namespace agent::config {

class ModelResolver {
public:
    static std::string resolve(const std::string& model_ref, const std::string& base_models_dir) {
        if (model_ref.empty()) return "";

        std::filesystem::path ref(model_ref);

        // 1. Jika path absolut atau sudah file nyata, gunakan langsung
        if (ref.is_absolute() && std::filesystem::exists(ref)) {
            return ref.string();
        }
        if (std::filesystem::exists(ref)) {
            return std::filesystem::canonical(ref).string();
        }

        // 2. Cari di dalam base_models_dir
        if (!base_models_dir.empty()) {
            std::filesystem::path dir(base_models_dir);

            // Coba: models_dir / <name>.gguf
            auto p1 = dir / (model_ref + ".gguf");
            if (std::filesystem::exists(p1)) return std::filesystem::canonical(p1).string();

            // Coba: models_dir / <name> / <name>.gguf
            auto p2 = dir / model_ref / (model_ref + ".gguf");
            if (std::filesystem::exists(p2)) return std::filesystem::canonical(p2).string();

            // Coba: models_dir / <name>
            auto p3 = dir / model_ref;
            if (std::filesystem::exists(p3) && !std::filesystem::is_directory(p3)) {
                return std::filesystem::canonical(p3).string();
            }
        }

        // Fallback: kembalikan apa adanya (biarkan runtime yang melaporkan error)
        return model_ref;
    }
};

} // namespace agent::config