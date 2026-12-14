#include <microvm/service/vm_manager.hpp>

#include <gtest/gtest.h>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <future>
#include <string>
#include <thread>
#include <utility>
#include <vector>
#include <signal.h>
#include <unistd.h>

namespace fs = std::filesystem;
using namespace microvm::service;
using namespace microvm::platform;
using namespace std::chrono_literals;

TEST(ResourceManagerTest, AccountsForAllResources)
{
    ResourceManager resources{{2, 3, 384}};
    ASSERT_TRUE(resources.reserve({2, 256}));
    ASSERT_TRUE(resources.reserve({1, 128}));
    EXPECT_EQ(resources.usage().vms, 2U);
    EXPECT_EQ(resources.usage().vcpus, 3U);
    EXPECT_EQ(resources.usage().memory_mib, 384U);
    EXPECT_FALSE(resources.reserve({1, 128}));
    resources.release({2, 256});
    ASSERT_TRUE(resources.reserve({2, 256}));
    resources.release({2, 256});
    resources.release({1, 128});
    EXPECT_EQ(resources.usage().vms, 0U);
    EXPECT_EQ(resources.usage().vcpus, 0U);
    EXPECT_EQ(resources.usage().memory_mib, 0U);
}

TEST(ResourceManagerTest, RejectsCpuMemoryAndInvalidRequests)
{
    ResourceManager cpu{{8, 1, 1024}};
    ResourceManager memory{{8, 8, 128}};
    EXPECT_FALSE(cpu.reserve({2, 128}));
    EXPECT_FALSE(memory.reserve({1, 256}));
    EXPECT_FALSE(cpu.reserve({0, 128}));
    EXPECT_FALSE(memory.reserve({1, 64}));
    EXPECT_EQ(cpu.usage().vms, 0U);
    EXPECT_EQ(memory.usage().vms, 0U);
}

class VmManagerTest : public ::testing::Test {
protected:
    fs::path base_;
    VmManagerConfig config_;
    std::unique_ptr<VmManager> manager_;

    void SetUp() override
    {
        char pattern[] = "/tmp/microvm-manager-test-XXXXXX";
        const char* path = ::mkdtemp(pattern);
        ASSERT_NE(path, nullptr);
        base_ = path;
        config_.instance_base = base_ / "instances";
        fs::create_directory(config_.instance_base);
        fs::permissions(config_.instance_base, fs::perms::owner_all,
            fs::perm_options::replace);
        config_.busybox_binary = base_ / "fake-busybox";
        std::ofstream{config_.busybox_binary} << "test fixture\n";
        config_.runner_binary = base_ / "fake-runner";
        config_.limits = {4, 4, 512};
        config_.workers = {2, 8};
        config_.max_records = 16;
    }

    void TearDown() override
    {
        manager_.reset();
        if (!base_.empty()) {
            std::error_code ec;
            // The quarantine test deliberately creates an inaccessible directory.
            std::error_code scan_error;
            for (const auto& entry : fs::directory_iterator(config_.instance_base, scan_error)) {
                std::error_code ignored;
                fs::permissions(entry.path() / "rootfs/blocked", fs::perms::owner_all,
                    fs::perm_options::replace, ignored);
            }
            fs::remove_all(base_, ec);
            EXPECT_FALSE(ec);
        }
    }

    void start(const std::string& body)
    {
        {
            std::ofstream script{config_.runner_binary};
            script << "#!/bin/sh\n" << body << '\n';
            script.close();
            ASSERT_TRUE(script.good());
        }
        fs::permissions(config_.runner_binary, fs::perms::owner_all,
            fs::perm_options::replace);
        auto manager = VmManager::create(config_);
        ASSERT_TRUE(manager.has_value());
        manager_ = std::move(*manager);
    }

    static CreateVmRequest request()
    {
        return {{1, 128}, "#!/bin/sh\nexit 0\n"};
    }
};

TEST_F(VmManagerTest, NormalExitReclaimsResources)
{
    ASSERT_NO_FATAL_FAILURE(start("test -f \"$1/smoke.sh\" && test -f \"$2\" || exit 99\nexit 23"));
    auto id = manager_->create_vm(request());
    ASSERT_TRUE(id);
    auto info = manager_->wait_terminal(*id, 5s);
    ASSERT_TRUE(info);
    EXPECT_EQ(info->state, VmState::Exited);
    ASSERT_TRUE(info->exit);
    EXPECT_EQ(info->exit->kind, ExitKind::Exited);
    EXPECT_EQ(info->exit->status, 23);
    EXPECT_EQ(manager_->usage().vms, 0U);
    EXPECT_TRUE(fs::is_empty(config_.instance_base));
    EXPECT_TRUE(manager_->remove(*id));
    EXPECT_FALSE(manager_->inspect(*id));
}

TEST_F(VmManagerTest, PassesRequestedResourcesToRunner)
{
    config_.limits = {4, 8, 1024};
    ASSERT_NO_FATAL_FAILURE(start("test \"$3\" = 2 && test \"$4\" = 256 || exit 99\nexit 0"));
    auto req = request();
    req.resources = {2, 256};
    auto id = manager_->create_vm(std::move(req));
    ASSERT_TRUE(id);
    auto info = manager_->wait_terminal(*id, 5s);
    ASSERT_TRUE(info);
    ASSERT_TRUE(info->exit);
    EXPECT_TRUE(info->exit->successful());
    EXPECT_EQ(info->resources.vcpus, 2);
    EXPECT_EQ(info->resources.memory_mib, 256U);
}

TEST_F(VmManagerTest, AdmissionRejectsOverCapacity)
{
    config_.limits = {1, 1, 128};
    ASSERT_NO_FATAL_FAILURE(start("exec /usr/bin/sleep 30"));
    auto id = manager_->create_vm(request());
    ASSERT_TRUE(id);
    auto rejected = manager_->create_vm(request());
    ASSERT_FALSE(rejected);
    EXPECT_EQ(rejected.error().code, std::errc::resource_unavailable_try_again);
    EXPECT_EQ(manager_->usage().vms, 1U);
    EXPECT_FALSE(manager_->remove(*id));
    ASSERT_TRUE(manager_->stop(*id));
    auto info = manager_->wait_terminal(*id, 5s);
    ASSERT_TRUE(info);
    EXPECT_TRUE(info->state == VmState::Canceled || info->state == VmState::Exited);
    EXPECT_EQ(manager_->usage().vms, 0U);
    EXPECT_TRUE(fs::is_empty(config_.instance_base));
    auto next = manager_->create_vm(request());
    ASSERT_TRUE(next);
    EXPECT_NE(*next, *id);
}

TEST_F(VmManagerTest, StopSignalsSpawnedChild)
{
    ASSERT_NO_FATAL_FAILURE(start("exec /usr/bin/sleep 30"));
    auto id = manager_->create_vm(request());
    ASSERT_TRUE(id);
    const auto deadline = std::chrono::steady_clock::now() + 5s;
    bool spawned = false;
    while (std::chrono::steady_clock::now() < deadline) {
        auto info = manager_->inspect(*id);
        ASSERT_TRUE(info);
        if (info->state == VmState::Starting) { spawned = true; break; }
        if (terminal(info->state)) break;
        std::this_thread::sleep_for(1ms);
    }
    ASSERT_TRUE(spawned);
    EXPECT_EQ(manager_->usage().memory_mib, 128U);
    ASSERT_TRUE(manager_->stop(*id));
    auto info = manager_->wait_terminal(*id, 5s);
    ASSERT_TRUE(info);
    EXPECT_EQ(info->state, VmState::Exited);
    ASSERT_TRUE(info->exit);
    EXPECT_EQ(info->exit->kind, ExitKind::Signaled);
    EXPECT_EQ(info->exit->status, SIGKILL);
    EXPECT_EQ(manager_->usage().vms, 0U);
}

TEST_F(VmManagerTest, ProvisionFailureRollsBack)
{
    ASSERT_NO_FATAL_FAILURE(start("exit 0"));
    fs::remove(config_.busybox_binary);
    auto id = manager_->create_vm(request());
    ASSERT_TRUE(id);
    auto info = manager_->wait_terminal(*id, 5s);
    ASSERT_TRUE(info);
    EXPECT_EQ(info->state, VmState::Failed);
    EXPECT_TRUE(info->error);
    EXPECT_EQ(manager_->usage().vms, 0U);
    EXPECT_TRUE(fs::is_empty(config_.instance_base));
}

TEST_F(VmManagerTest, SpawnFailureRollsBack)
{
    ASSERT_NO_FATAL_FAILURE(start("exit 0"));
    fs::remove(config_.runner_binary);
    auto id = manager_->create_vm(request());
    ASSERT_TRUE(id);
    auto info = manager_->wait_terminal(*id, 5s);
    ASSERT_TRUE(info);
    EXPECT_EQ(info->state, VmState::Failed);
    EXPECT_EQ(info->error, std::errc::no_such_file_or_directory);
    EXPECT_EQ(manager_->usage().vms, 0U);
    EXPECT_TRUE(fs::is_empty(config_.instance_base));
}

TEST_F(VmManagerTest, ConcurrentAdmissionRespectsLimits)
{
    ASSERT_NO_FATAL_FAILURE(start("exec /usr/bin/sleep 30"));
    std::vector<std::future<microvm::Result<VmId>>> calls;
    for (int i = 0; i < 12; ++i) {
        calls.push_back(std::async(std::launch::async, [this] {
            return manager_->create_vm(request());
        }));
    }
    std::size_t accepted = 0;
    for (auto& call : calls) {
        auto result = call.get();
        if (result) ++accepted;
        else EXPECT_EQ(result.error().code, std::errc::resource_unavailable_try_again);
    }
    EXPECT_EQ(accepted, 4U);
    EXPECT_EQ(manager_->usage().vms, 4U);
    EXPECT_EQ(manager_->list().size(), 4U);
    manager_->shutdown();
    EXPECT_EQ(manager_->usage().vms, 0U);
    EXPECT_TRUE(fs::is_empty(config_.instance_base));
    for (const auto& vm : manager_->list()) EXPECT_EQ(vm.state, VmState::Exited);
    EXPECT_FALSE(manager_->create_vm(request()));
}

TEST_F(VmManagerTest, BoundsHistoricalRecords)
{
    config_.max_records = 1;
    ASSERT_NO_FATAL_FAILURE(start("exit 0"));
    auto id = manager_->create_vm(request());
    ASSERT_TRUE(id);
    ASSERT_TRUE(manager_->wait_terminal(*id, 5s));
    EXPECT_EQ(manager_->usage().vms, 0U);
    EXPECT_FALSE(manager_->create_vm(request()));
    ASSERT_TRUE(manager_->remove(*id));
    EXPECT_TRUE(manager_->create_vm(request()));
}

TEST_F(VmManagerTest, WaitTimeoutDoesNotStopChild)
{
    ASSERT_NO_FATAL_FAILURE(start("exec /usr/bin/sleep 30"));
    auto id = manager_->create_vm(request());
    ASSERT_TRUE(id);
    auto result = manager_->wait_terminal(*id, 10ms);
    ASSERT_FALSE(result);
    EXPECT_EQ(result.error().code, std::errc::timed_out);
    EXPECT_EQ(manager_->usage().vms, 1U);
    ASSERT_TRUE(manager_->stop(*id));
    ASSERT_TRUE(manager_->wait_terminal(*id, 5s));
}

TEST_F(VmManagerTest, RejectsInvalidWorkloadAndResources)
{
    ASSERT_NO_FATAL_FAILURE(start("exit 0"));
    auto req = request();
    req.workload_script.clear();
    EXPECT_FALSE(manager_->create_vm(std::move(req)));
    req = request();
    req.resources.vcpus = 0;
    EXPECT_FALSE(manager_->create_vm(std::move(req)));
    EXPECT_TRUE(manager_->list().empty());
    EXPECT_EQ(manager_->usage().vms, 0U);
}

TEST_F(VmManagerTest, CleanupFailureQuarantinesInstance)
{
    if (::geteuid() == 0) GTEST_SKIP() << "Permission test requires an unprivileged user";
    ASSERT_NO_FATAL_FAILURE(start("mkdir \"$1/blocked\" && touch \"$1/blocked/file\" && chmod 000 \"$1/blocked\" || exit 99\nexit 0"));
    auto id = manager_->create_vm(request());
    ASSERT_TRUE(id);
    auto info = manager_->wait_terminal(*id, 5s);
    ASSERT_TRUE(info);
    EXPECT_EQ(info->state, VmState::Quarantined);
    EXPECT_EQ(manager_->usage().vms, 1U);
    EXPECT_FALSE(info->retained_directory.empty());
    EXPECT_TRUE(fs::exists(info->retained_directory));
    EXPECT_FALSE(manager_->remove(*id));
    manager_->shutdown();
    EXPECT_TRUE(fs::exists(info->retained_directory));
}
