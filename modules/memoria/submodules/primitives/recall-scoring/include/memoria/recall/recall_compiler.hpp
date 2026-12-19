#pragma once
#include "memoria/recall/recall_types.hpp"
namespace simulacrum::memoria {
class RecallCompiler {
public:
    static CompiledRecallPlan compile(const RecallRequest& request, const RecallConfig& config);
    static std::string normalize_query(const std::string& raw);
};
}
