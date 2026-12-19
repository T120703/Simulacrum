#pragma once
#include "memoria/engine/memoria_config.hpp"
#include "memoria/common/path_utils.hpp"
#include "memoria/common/status.hpp"
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>
struct sqlite3;
namespace simulacrum::memoria {
class ShardManager {
public:
 ShardManager()=default; ~ShardManager(); ShardManager(const ShardManager&)=delete; ShardManager& operator=(const ShardManager&)=delete;
 Result<void> open(const std::string&,const MemoriaConfig&); void close(); bool is_open() const noexcept;
 Result<void> put_record(const std::string&,const MemoryRecord&); Result<MemoryRecord> get_record(const std::string&,const std::string&);
 Result<bool> remove_record(const std::string&,const std::string&); Result<void> update_system_fields(const std::string&,const SystemFields&);
 Result<void> move_record(const std::string&,const std::string&,const MemoryRecord&);
 Result<std::vector<MemoryRecord>> list_records(const std::string&,const std::string& status_filter="");
 std::string shard_file_path(const std::string&) const;
private:
 Result<sqlite3*> get_or_open_shard_locked(const std::string&);
 mutable std::mutex mutex_; bool open_=false; std::string shards_dir_; MemoriaConfig cfg_; std::unordered_map<std::string,sqlite3*> shards_;
};
}
