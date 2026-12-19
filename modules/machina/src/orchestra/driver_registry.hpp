#pragma once

#include "machina/config.hpp"
#include "machina/status.hpp"
#include "machina/types.hpp"
#include "primitive/driver_spi.hpp"

#include <memory>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace simulacrum::machina {

class DriverRegistry {
public:
    DriverRegistry() = default;
    ~DriverRegistry() { shutdown_all(); }
    DriverRegistry(const DriverRegistry&) = delete;
    DriverRegistry& operator=(const DriverRegistry&) = delete;

    void register_builtin_drivers();
    void register_driver(std::shared_ptr<IBackendDriver> driver);
    static std::string resolve_backend_name(Modality modality, const std::string& requested,
                                            const MachinaConfig& cfg);
    Result<std::shared_ptr<IBackendDriver>> resolve(Modality modality,
        const std::string& requested_backend, const MachinaConfig& cfg);
    void update_config(const MachinaConfig& cfg);
    void shutdown_all();
private:
    struct Entry {
        std::shared_ptr<IBackendDriver> driver;
        std::mutex init_mutex;
        bool initialized = false;
    };
    mutable std::mutex mutex_;
    mutable std::shared_mutex lifecycle_mutex_;
    bool shutdown_ = false;
    std::unordered_map<std::string, std::shared_ptr<Entry>> drivers_;
};

} // namespace simulacrum::machina
