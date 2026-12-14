#include <microvm/http/vm_api.hpp>
#include <drogon/drogon.h>
#include <json/json.h>

#include <charconv>
#include <cstddef>
#include <functional>
#include <exception>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace microvm::http {
namespace {
using namespace drogon;
using namespace service;
using Response = HttpResponsePtr;
using Callback = std::function<void(const HttpResponsePtr&)>;
constexpr std::string_view Collection = "/api/v1/vms";
constexpr std::string_view ItemPrefix = "/api/v1/vms/";
constexpr std::size_t MaxScript = 64 * 1024;
constexpr std::size_t MaxBody = 512 * 1024;

Response json_response(Json::Value value, HttpStatusCode status = k200OK)
{
    auto response = HttpResponse::newHttpJsonResponse(std::move(value));
    response->setStatusCode(status);
    response->addHeader("Cache-Control", "no-store");
    response->addHeader("X-Content-Type-Options", "nosniff");
    return response;
}

Response error_response(HttpStatusCode status, const char* code, const char* message)
{
    Json::Value body(Json::objectValue);
    body["error"]["code"] = code;
    body["error"]["message"] = message;
    auto response = json_response(std::move(body), status);
    if (status == k503ServiceUnavailable) response->addHeader("Retry-After", "1");
    return response;
}

Response manager_error(const Error& error)
{
    const auto ec = error.code;
    if (ec == std::errc::invalid_argument)
        return error_response(k400BadRequest, "invalid_request", "Invalid VM request");
    if (ec == std::errc::no_such_file_or_directory)
        return error_response(k404NotFound, "not_found", "VM not found");
    if (ec == std::errc::device_or_resource_busy || ec == std::errc::state_not_recoverable)
        return error_response(k409Conflict, "conflict", "VM is active or quarantined");
    if (ec == std::errc::resource_unavailable_try_again || ec == std::errc::operation_canceled)
        return error_response(k503ServiceUnavailable, "unavailable", "Capacity exhausted or manager closed");
    // Avoid returning host paths or native implementation details.
    return error_response(k500InternalServerError, "internal_error", "VM operation failed");
}

const char* state_name(VmState state) noexcept
{
    switch (state) {
        case VmState::Queued: return "queued";
        case VmState::Provisioning: return "provisioning";
        case VmState::Starting: return "starting";
        case VmState::Stopping: return "stopping";
        case VmState::Cleaning: return "cleaning";
        case VmState::Exited: return "exited";
        case VmState::Failed: return "failed";
        case VmState::Canceled: return "canceled";
        case VmState::Quarantined: return "quarantined";
    }
    return "unknown";
}

const char* exit_name(platform::ExitKind kind) noexcept
{
    switch (kind) {
        case platform::ExitKind::Exited: return "exited";
        case platform::ExitKind::Signaled: return "signaled";
        case platform::ExitKind::CoreDumped: return "core_dumped";
    }
    return "unknown";
}

Json::Value serialize(const VmInfo& vm)
{
    Json::Value body(Json::objectValue);
    // JSON strings preserve all 64 bits for JavaScript clients.
    body["id"] = std::to_string(vm.id);
    body["state"] = state_name(vm.state);
    body["terminal"] = terminal(vm.state);
    body["resources"]["vcpus"] = static_cast<Json::UInt>(vm.resources.vcpus);
    body["resources"]["memory_mib"] = static_cast<Json::UInt>(vm.resources.memory_mib);
    body["exit"] = Json::nullValue;
    if (vm.exit) {
        body["exit"]["kind"] = exit_name(vm.exit->kind);
        body["exit"]["status"] = vm.exit->status;
        body["exit"]["successful"] = vm.exit->successful();
    }
    body["error"] = Json::nullValue;
    if (vm.error) body["error"]["code"] = vm.error.value();
    return body;
}

std::optional<VmId> parse_id(std::string_view text)
{
    if (text.empty() || text.size() > 20 || text.front() == '0') return std::nullopt;
    VmId id{};
    const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), id);
    if (ec != std::errc{} || end != text.data() + text.size() || id == 0) return std::nullopt;
    return id;
}

bool integer_between(const Json::Value& value, Json::UInt64 low, Json::UInt64 high)
{
    // isUInt64 alone may accept integral floating point JSON values.
    if ((value.type() != Json::intValue && value.type() != Json::uintValue) || !value.isUInt64())
        return false;
    const auto number = value.asUInt64();
    return number >= low && number <= high;
}

Response create_vm(VmManager& manager, const HttpRequestPtr& request)
{
    if (request->getHeader("content-type") != "application/json")
        return error_response(k415UnsupportedMediaType, "unsupported_media_type", "Use Content-Type: application/json");
    const auto body = request->body();
    if (body.size() > MaxBody)
        return error_response(k413RequestEntityTooLarge, "body_too_large", "Request body exceeds limit");
    if (body.empty())
        return error_response(k400BadRequest, "invalid_json", "JSON object required");

    Json::CharReaderBuilder builder;
    Json::CharReaderBuilder::strictMode(&builder.settings_);
    builder["stackLimit"] = 32;
    builder["rejectDupKeys"] = true;
    builder["failIfExtra"] = true;
    std::unique_ptr<Json::CharReader> reader{builder.newCharReader()};
    Json::Value input;
    std::string errors;
    try {
        if (!reader->parse(body.data(), body.data() + body.size(), &input, &errors) || !input.isObject())
            return error_response(k400BadRequest, "invalid_json", "Valid JSON object required");
    } catch (const Json::Exception&) {
        return error_response(k400BadRequest, "invalid_json", "Valid JSON object required");
    }

    for (const auto& field : input.getMemberNames()) {
        if (field != "vcpus" && field != "memory_mib" && field != "workload_script")
            return error_response(k400BadRequest, "unknown_field", "Unexpected request field");
    }
    CreateVmRequest vm;
    if (input.isMember("vcpus")) {
        const auto& value = input["vcpus"];
        if (!integer_between(value, 1, 255))
            return error_response(k400BadRequest, "invalid_vcpus", "vcpus must be an integer from 1 to 255");
        vm.resources.vcpus = static_cast<std::uint8_t>(value.asUInt64());
    }
    if (input.isMember("memory_mib")) {
        const auto& value = input["memory_mib"];
        if (!integer_between(value, 128, std::numeric_limits<std::uint32_t>::max()))
            return error_response(k400BadRequest, "invalid_memory", "memory_mib must be an integer of at least 128 within uint32 range");
        vm.resources.memory_mib = static_cast<std::uint32_t>(value.asUInt64());
    }
    if (!input.isMember("workload_script") || !input["workload_script"].isString())
        return error_response(k400BadRequest, "invalid_workload", "workload_script must be a string");
    vm.workload_script = input["workload_script"].asString();
    if (vm.workload_script.empty() || vm.workload_script.size() > MaxScript ||
        vm.workload_script.find('\0') != std::string::npos)
        return error_response(k400BadRequest, "invalid_workload", "Script must contain 1 to 65536 bytes and no NUL");

    auto id = manager.create_vm(std::move(vm));
    if (!id) return manager_error(id.error());
    Json::Value result(Json::objectValue);
    result["id"] = std::to_string(*id);
    result["accepted"] = true;
    // The worker may already have changed state; do not claim it is queued.
    auto response = json_response(std::move(result), k202Accepted);
    response->addHeader("Location", std::string{ItemPrefix} + std::to_string(*id));
    return response;
}

Response wrong_method(const char* allowed)
{
    auto response = error_response(k405MethodNotAllowed, "method_not_allowed", "HTTP method not supported for this resource");
    response->addHeader("Allow", allowed);
    return response;
}

Response dispatch(VmManager& manager, const HttpRequestPtr& request)
{
    const std::string_view path = request->path();
    const auto method = request->method();
    if (path == "/health") {
        if (method != Get) return wrong_method("GET");
        Json::Value body(Json::objectValue);
        body["status"] = "ok"; // HTTP liveness only.
        body["version"] = "0.7.0";
        return json_response(std::move(body));
    }
    if (path == "/api/v1/resources") {
        if (method != Get) return wrong_method("GET");
        const auto usage = manager.usage();
        Json::Value body(Json::objectValue);
        body["vms"] = static_cast<Json::UInt64>(usage.vms);
        body["vcpus"] = static_cast<Json::UInt64>(usage.vcpus);
        body["memory_mib"] = static_cast<Json::UInt64>(usage.memory_mib);
        return json_response(std::move(body));
    }
    if (path == Collection) {
        if (method == Post) return create_vm(manager, request);
        if (method != Get) return wrong_method("GET, POST");
        Json::Value body(Json::objectValue);
        body["vms"] = Json::Value(Json::arrayValue);
        for (const auto& vm : manager.list()) body["vms"].append(serialize(vm));
        return json_response(std::move(body));
    }
    if (!path.starts_with(ItemPrefix))
        return error_response(k404NotFound, "not_found", "Route not found");
    auto suffix = path.substr(ItemPrefix.size());
    const bool stop = suffix.ends_with("/stop");
    if (stop) suffix.remove_suffix(5);
    if (suffix.find('/') != std::string_view::npos)
        return error_response(k404NotFound, "not_found", "Route not found");
    const auto id = parse_id(suffix);
    if (!id) return error_response(k400BadRequest, "invalid_id", "Invalid VM ID");
    if (stop) {
        if (method != Post) return wrong_method("POST");
        auto result = manager.stop(*id);
        if (!result) return manager_error(result.error());
        Json::Value body(Json::objectValue);
        body["id"] = std::to_string(*id);
        body["accepted"] = true;
        return json_response(std::move(body), k202Accepted);
    }
    if (method == Get) {
        auto vm = manager.inspect(*id);
        return vm ? json_response(serialize(*vm)) : manager_error(vm.error());
    }
    if (method == Delete) {
        auto result = manager.remove(*id);
        if (!result) return manager_error(result.error());
        auto response = HttpResponse::newHttpResponse();
        response->setStatusCode(k204NoContent);
        response->addHeader("Cache-Control", "no-store");
        return response;
    }
    return wrong_method("GET, DELETE");
}
} // namespace

void register_vm_api(std::shared_ptr<VmManager> manager, std::uint16_t port)
{
    const auto host = "127.0.0.1:" + std::to_string(port);
    // Defense in depth for local development, NOT authentication.
    app().registerSyncAdvice([host](const HttpRequestPtr& request) -> Response {
        if (request->getHeader("host") != host || !request->getHeader("origin").empty())
            return error_response(k403Forbidden, "local_only", "Use the loopback CLI endpoint; browser origins are not accepted");
        if ((request->method() == Post || request->method() == Delete) &&
            request->getHeader("x-microvm-client") != "local")
            return error_response(k403Forbidden, "client_header_required", "Use X-MicroVM-Client: local");
        // Prevent unknown requests reaching the static-file router.
        const std::string_view path = request->path();
        if (path != "/health" && path != "/api/v1/resources" &&
            path != Collection && !path.starts_with(ItemPrefix))
            return error_response(k404NotFound, "not_found", "Route not found");
        if (path.starts_with(ItemPrefix)) {
            auto suffix = path.substr(ItemPrefix.size());
            if (suffix.ends_with("/stop")) suffix.remove_suffix(5);
            if (!parse_id(suffix))
                return error_response(k400BadRequest, "invalid_id", "Invalid VM ID");
        }
        if (request->method() != Get && request->method() != Post && request->method() != Delete)
            return wrong_method("GET, POST, DELETE");
        return nullptr;
    });
    app().registerHandlerViaRegex("^/.*$",
        [manager = std::move(manager)](const HttpRequestPtr& request, Callback&& callback) {
            Response response;
            try {
                response = dispatch(*manager, request);
            } catch (const std::exception&) {
                response = error_response(k500InternalServerError, "internal_error", "Request processing failed");
            }
            callback(response);
        }, {Get, Post, Delete});
    app().setCustomErrorHandler([](HttpStatusCode code) {
        return error_response(code, "http_error", "HTTP request rejected");
    });
}
} // namespace microvm::http
