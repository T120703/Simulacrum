#include "rag-store/store_manager.hpp"
#include "manager/store_lease_impl.hpp"

namespace simulacrum::rag {

StoreLease::StoreLease(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
StoreLease::~StoreLease() = default;
StoreLease::StoreLease(StoreLease&&) noexcept = default;
StoreLease& StoreLease::operator=(StoreLease&&) noexcept = default;

RagStore* StoreLease::get() const {
    return (impl_ && impl_->entry && impl_->entry->store) ? impl_->entry->store.get() : nullptr;
}

} // namespace simulacrum::rag
