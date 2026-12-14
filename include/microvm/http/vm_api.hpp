#pragma once

#include <microvm/service/vm_manager.hpp>
#include <drogon/HttpRequest.h>
#include <drogon/HttpResponse.h>
#include <memory>
#include <cstdint>

namespace microvm::http {

// Register once, before app().run(). The handlers share ownership of manager.
void register_vm_api(std::shared_ptr<service::VmManager> manager,
                     std::uint16_t port);

} // namespace microvm::http
