#pragma once

/**
 * =============================================================================
 * Llama Agent - Configuration Domain Umbrella Header
 * =============================================================================
 * Menangani konfigurasi mandiri per peran (Role Package):
 * 1. JMin JSON     : Parser JSON tanpa dependensi luar (zero-overhead).
 * 2. ModelResolver : Resolusi otomatis nama alias -> berkas .gguf.
 * 3. RoleRegistry  : Auto-discovery folder config/<role>/ dan Lazy Loader model.
 * =============================================================================
 */

#include "common/jmin.hpp"
#include "config/global_config.hpp"
#include "config/model_resolver.hpp"
#include "config/role_profile.hpp"
#include "config/role_registry.hpp"

namespace agent {
    using RoleRegistry = ::agent::config::RoleRegistry;
    using GlobalConfig = ::agent::config::GlobalConfig;
    using RoleProfile  = ::agent::config::RoleProfile;
}