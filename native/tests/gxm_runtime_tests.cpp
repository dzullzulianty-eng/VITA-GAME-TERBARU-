#include "vitabru/gxm/runtime.hpp"

#include <array>
#include <cstdint>
#include <exception>
#include <iostream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

using namespace vitabru::armv7;
using namespace vitabru::gxm;

namespace {

struct Failure final : std::runtime_error {
    using std::runtime_error::runtime_error;
};

#define CHECK(expression) \
    do { if (!(expression)) throw Failure(std::string("failed: ") + #expression + " at line " + std::to_string(__LINE__)); } while (false)

constexpr std::uint32_t kVirtualBase = 0x81000000U;
constexpr std::uint32_t kPhysicalBase = 0x31000000U;

struct GuestFixture {
    PhysicalMemory physical;
    VirtualMemory memory;

    GuestFixture() : memory(physical) {
        physical.add_region(kPhysicalBase, 0x10000U, PhysicalMemoryKind::MainRam,
                            PhysicalMemory::ReadWrite, "GXM test guest memory");
        memory.map(kVirtualBase, kPhysicalBase, 0x10000U, PagePermissions::user_rw());
    }

    void put16(std::uint32_t address, std::uint16_t value) {
        memory.write16(address, value, MemoryPrivilege::User);
    }

    void put32(std::uint32_t address, std::uint32_t value) {
        memory.write32(address, value, MemoryPrivilege::User);
    }

    void put_initialize_params() {
        put32(kVirtualBase + 0x100U, 0U);
        put32(kVirtualBase + 0x104U, 0U);
        put32(kVirtualBase + 0x108U, 0U);
        put32(kVirtualBase + 0x10CU, 0U);
        put32(kVirtualBase + 0x110U, 0x00040000U);
    }

    void put_context_params() {
        const std::array<std::uint32_t, 11U> values{
            kVirtualBase + 0x2000U, 0x800U,
            kVirtualBase + 0x3000U, 0x1000U,
            kVirtualBase + 0x4000U, 0x1000U,
            kVirtualBase + 0x5000U, 0x1000U,
            kVirtualBase + 0x6000U, 0x1000U,
            0U
        };
        for (std::size_t i = 0; i < values.size(); ++i)
            put32(kVirtualBase + 0x120U + static_cast<std::uint32_t>(i * 4U), values[i]);
    }

    void put_render_target_params(std::uint16_t width = 960U, std::uint16_t height = 544U) {
        put32(kVirtualBase + 0x150U, 0U);
        put16(kVirtualBase + 0x154U, width);
        put16(kVirtualBase + 0x156U, height);
        put16(kVirtualBase + 0x158U, 1U);
        put16(kVirtualBase + 0x15AU, 0U);
        put32(kVirtualBase + 0x15CU, 0U);
        put32(kVirtualBase + 0x160U, 0xFFFFFFFFU);
    }

    void put_scene_parameters() {
        put32(kVirtualBase + 0x180U, 959U);
        put32(kVirtualBase + 0x184U, 543U);
        for (std::uint32_t i = 0; i < 12U; ++i) put32(kVirtualBase + 0x1A0U + i * 4U, 0U);
        for (std::uint32_t i = 0; i < 5U; ++i) put32(kVirtualBase + 0x1E0U + i * 4U, 0U);
    }
};

class RecordingBackend final : public Backend {
public:
    Error next_error{Error::None};
    std::size_t initialize_calls{};
    std::size_t terminate_calls{};
    std::size_t create_context_calls{};
    std::size_t destroy_context_calls{};
    std::size_t create_target_calls{};
    std::size_t destroy_target_calls{};
    std::size_t submit_calls{};
    ScenePacket last_scene{};

    Error consume_error() {
        const Error result = next_error;
        next_error = Error::None;
        return result;
    }

    Error initialize(const InitializeInfo&) noexcept override { ++initialize_calls; return consume_error(); }
    Error terminate() noexcept override { ++terminate_calls; return consume_error(); }
    Error create_context(std::uint32_t, const ContextInfo&) noexcept override { ++create_context_calls; return consume_error(); }
    Error destroy_context(std::uint32_t) noexcept override { ++destroy_context_calls; return consume_error(); }
    Error create_render_target(std::uint32_t, const RenderTargetInfo&) noexcept override { ++create_target_calls; return consume_error(); }
    Error destroy_render_target(std::uint32_t) noexcept override { ++destroy_target_calls; return consume_error(); }
    Error submit_scene(const ScenePacket& scene, VirtualMemory&) noexcept override {
        ++submit_calls;
        last_scene = scene;
        return consume_error();
    }
};

void initialize_runtime(GuestFixture& guest, Runtime& runtime) {
    guest.put_initialize_params();
    CHECK(runtime.initialize(kVirtualBase + 0x100U));
}

void test_abi_sizes_and_sdk_error_codes() {
    CHECK(sizeof(abi::InitializeParams32) == 0x14U);
    CHECK(sizeof(abi::ContextParams32) == 0x2CU);
    CHECK(sizeof(abi::RenderTargetParams32) == 0x14U);
    CHECK(sizeof(abi::ColorSurfaceWords) == 0x30U);
    CHECK(sce_error_code(Error::NotInitialized) == 0x805B0000U);
    CHECK(sce_error_code(Error::InvalidIndexCount) == 0x805B000DU);
}

void test_initialize_validation_and_lifecycle() {
    GuestFixture guest;
    RecordingBackend backend;
    Runtime runtime(guest.memory, backend);

    CHECK(runtime.create_context(kVirtualBase + 0x120U).error == Error::NotInitialized);
    guest.put_initialize_params();
    guest.put32(kVirtualBase + 0x110U, 0x00020000U);
    CHECK(runtime.initialize(kVirtualBase + 0x100U).error == Error::InvalidValue);

    guest.put_initialize_params();
    CHECK(runtime.initialize(kVirtualBase + 0x100U));
    CHECK(runtime.initialized());
    CHECK(runtime.initialize(kVirtualBase + 0x100U).error == Error::AlreadyInitialized);
    CHECK(runtime.terminate());
    CHECK(!runtime.initialized());
    CHECK(backend.initialize_calls == 1U);
    CHECK(backend.terminate_calls == 1U);
}

void test_context_and_target_creation_validate_guest_ranges() {
    GuestFixture guest;
    RecordingBackend backend;
    Runtime runtime(guest.memory, backend);
    initialize_runtime(guest, runtime);

    guest.put_context_params();
    const auto context = runtime.create_context(kVirtualBase + 0x120U);
    CHECK(context);
    CHECK(runtime.context_count() == 1U);

    guest.put_render_target_params();
    const auto target = runtime.create_render_target(kVirtualBase + 0x150U);
    CHECK(target);
    CHECK(runtime.render_target_count() == 1U);

    CHECK(runtime.terminate().error == Error::ResourceBusy);
    CHECK(runtime.destroy_context(context.handle));
    CHECK(runtime.destroy_render_target(target.handle));
    CHECK(runtime.terminate());
}

void test_scene_draw_snapshots_indices_and_signals_notifications() {
    GuestFixture guest;
    RecordingBackend backend;
    Runtime runtime(guest.memory, backend);
    initialize_runtime(guest, runtime);
    guest.put_context_params();
    guest.put_render_target_params();
    guest.put_scene_parameters();

    const auto context = runtime.create_context(kVirtualBase + 0x120U);
    const auto target = runtime.create_render_target(kVirtualBase + 0x150U);
    CHECK(context && target);

    CHECK(runtime.set_vertex_program(context.handle, kVirtualBase + 0x220U));
    CHECK(runtime.set_fragment_program(context.handle, kVirtualBase + 0x224U));
    CHECK(runtime.set_vertex_stream(context.handle, 0U, kVirtualBase + 0x240U));

    guest.put16(kVirtualBase + 0x260U, 0U);
    guest.put16(kVirtualBase + 0x262U, 1U);
    guest.put16(kVirtualBase + 0x264U, 2U);

    CHECK(runtime.begin_scene(context.handle, target.handle, 0U,
                              kVirtualBase + 0x180U, 0U, 0U,
                              kVirtualBase + 0x1A0U, kVirtualBase + 0x1E0U));
    CHECK(runtime.destroy_render_target(target.handle).error == Error::ResourceBusy);
    CHECK(runtime.draw(context.handle, 0U, 0U, kVirtualBase + 0x260U, 3U));

    guest.put32(kVirtualBase + 0x280U, kVirtualBase + 0x290U);
    guest.put32(kVirtualBase + 0x284U, 0x12345678U);
    guest.put32(kVirtualBase + 0x290U, 0U);
    CHECK(runtime.end_scene(context.handle, kVirtualBase + 0x280U, 0U));

    CHECK(backend.submit_calls == 1U);
    CHECK(backend.last_scene.draws.size() == 1U);
    CHECK(backend.last_scene.draws[0].indices.size() == 3U);
    CHECK(backend.last_scene.draws[0].indices[2] == 2U);
    CHECK(guest.memory.read32(kVirtualBase + 0x290U, MemoryPrivilege::User) == 0x12345678U);
    CHECK(runtime.destroy_render_target(target.handle));
    CHECK(runtime.destroy_context(context.handle));
    CHECK(runtime.terminate());
}

void test_unmapped_and_user_inaccessible_guest_ranges_are_rejected() {
    GuestFixture guest;
    RecordingBackend backend;
    Runtime runtime(guest.memory, backend);
    initialize_runtime(guest, runtime);

    CHECK(runtime.create_render_target(0x90000000U).error == Error::InvalidPointer);

    guest.physical.add_region(0x32000000U, 0x1000U, PhysicalMemoryKind::MainRam,
                              PhysicalMemory::ReadWrite, "kernel-only fixture");
    guest.memory.map(0x82000000U, 0x32000000U, 0x1000U, PagePermissions::kernel_rw());
    guest.put32(kVirtualBase + 0x150U, 0U);
    CHECK(runtime.create_render_target(0x82000000U).error == Error::InvalidPointer);
}

void test_draw_rejects_missing_programs_bad_format_and_out_of_range_indices() {
    GuestFixture guest;
    RecordingBackend backend;
    Runtime runtime(guest.memory, backend);
    initialize_runtime(guest, runtime);
    guest.put_context_params();
    guest.put_render_target_params();

    const auto context = runtime.create_context(kVirtualBase + 0x120U);
    const auto target = runtime.create_render_target(kVirtualBase + 0x150U);
    CHECK(context && target);
    CHECK(runtime.begin_scene(context.handle, target.handle, 0U, 0U, 0U, 0U, 0U, 0U));

    CHECK(runtime.draw(context.handle, 0U, 0U, kVirtualBase + 0x260U, 3U).error == Error::NullProgram);
    CHECK(runtime.set_vertex_program(context.handle, kVirtualBase + 0x220U));
    CHECK(runtime.set_fragment_program(context.handle, kVirtualBase + 0x224U));
    CHECK(runtime.draw(context.handle, 0U, 0xDEADBEEFU, kVirtualBase + 0x260U, 3U).error == Error::Unsupported);
    CHECK(runtime.draw(context.handle, 0U, 0U, 0x90000000U, 3U).error == Error::InvalidPointer);
    CHECK(runtime.draw(context.handle, 0U, 0U, kVirtualBase + 0x260U, 0U).error == Error::InvalidIndexCount);
}

void test_backend_submission_failure_keeps_scene_open_and_skips_notifications() {
    GuestFixture guest;
    RecordingBackend backend;
    Runtime runtime(guest.memory, backend);
    initialize_runtime(guest, runtime);
    guest.put_context_params();
    guest.put_render_target_params();

    const auto context = runtime.create_context(kVirtualBase + 0x120U);
    const auto target = runtime.create_render_target(kVirtualBase + 0x150U);
    CHECK(context && target);
    CHECK(runtime.begin_scene(context.handle, target.handle, 0U, 0U, 0U, 0U, 0U, 0U));

    guest.put32(kVirtualBase + 0x280U, kVirtualBase + 0x290U);
    guest.put32(kVirtualBase + 0x284U, 0xAABBCCDDU);
    guest.put32(kVirtualBase + 0x290U, 0x11111111U);
    backend.next_error = Error::Unsupported;
    CHECK(runtime.end_scene(context.handle, kVirtualBase + 0x280U, 0U).error == Error::Unsupported);
    CHECK(guest.memory.read32(kVirtualBase + 0x290U, MemoryPrivilege::User) == 0x11111111U);

    CHECK(runtime.end_scene(context.handle, kVirtualBase + 0x280U, 0U));
    CHECK(guest.memory.read32(kVirtualBase + 0x290U, MemoryPrivilege::User) == 0xAABBCCDDU);
}



void test_non_null_vertex_sync_object_is_rejected_in_immediate_context_path() {
    GuestFixture guest;
    RecordingBackend backend;
    Runtime runtime(guest.memory, backend);
    initialize_runtime(guest, runtime);
    guest.put_context_params();
    guest.put_render_target_params();

    const auto context = runtime.create_context(kVirtualBase + 0x120U);
    const auto target = runtime.create_render_target(kVirtualBase + 0x150U);
    CHECK(context && target);
    const auto result = runtime.begin_scene(context.handle, target.handle, 0U, 0U,
                                            kVirtualBase + 0x280U, 0U, 0U, 0U);
    CHECK(result.error == Error::InvalidPointer);
    CHECK(backend.submit_calls == 0U);
}

void test_guest_stream_is_revalidated_before_scene_submission() {
    GuestFixture guest;
    RecordingBackend backend;
    Runtime runtime(guest.memory, backend);
    initialize_runtime(guest, runtime);
    guest.put_context_params();
    guest.put_render_target_params();

    const auto context = runtime.create_context(kVirtualBase + 0x120U);
    const auto target = runtime.create_render_target(kVirtualBase + 0x150U);
    CHECK(context && target);
    CHECK(runtime.set_vertex_program(context.handle, kVirtualBase + 0x220U));
    CHECK(runtime.set_fragment_program(context.handle, kVirtualBase + 0x224U));
    CHECK(runtime.set_vertex_stream(context.handle, 0U, kVirtualBase + 0x7200U));

    guest.put16(kVirtualBase + 0x260U, 0U);
    guest.put16(kVirtualBase + 0x262U, 1U);
    guest.put16(kVirtualBase + 0x264U, 2U);
    CHECK(runtime.begin_scene(context.handle, target.handle, 0U, 0U, 0U, 0U, 0U, 0U));
    CHECK(runtime.draw(context.handle, 0U, 0U, kVirtualBase + 0x260U, 3U));

    guest.memory.unmap(kVirtualBase + 0x7000U, 0x1000U);
    CHECK(runtime.end_scene(context.handle, 0U, 0U).error == Error::InvalidPointer);
    CHECK(backend.submit_calls == 0U);
}

void test_malformed_render_target_and_lifecycle_order_are_rejected() {
    GuestFixture guest;
    RecordingBackend backend;
    Runtime runtime(guest.memory, backend);
    initialize_runtime(guest, runtime);
    guest.put_render_target_params(0U, 544U);
    CHECK(runtime.create_render_target(kVirtualBase + 0x150U).error == Error::InvalidValue);

    guest.put_render_target_params();
    const auto target = runtime.create_render_target(kVirtualBase + 0x150U);
    CHECK(target);
    CHECK(runtime.destroy_render_target(target.handle));
    CHECK(runtime.destroy_render_target(target.handle).error == Error::InvalidHandle);
}

} // namespace

int main() {
    const std::vector<std::pair<const char*, void (*)()>> tests{
        {"GXM ABI sizes and SDK error codes", test_abi_sizes_and_sdk_error_codes},
        {"GXM initialize validation and lifecycle", test_initialize_validation_and_lifecycle},
        {"GXM context and render target creation", test_context_and_target_creation_validate_guest_ranges},
        {"GXM scene draw and notification", test_scene_draw_snapshots_indices_and_signals_notifications},
        {"GXM guest memory permission checks", test_unmapped_and_user_inaccessible_guest_ranges_are_rejected},
        {"GXM draw validation", test_draw_rejects_missing_programs_bad_format_and_out_of_range_indices},
        {"GXM backend failure semantics", test_backend_submission_failure_keeps_scene_open_and_skips_notifications},
        {"GXM rejects unsupported vertex sync object", test_non_null_vertex_sync_object_is_rejected_in_immediate_context_path},
        {"GXM revalidates guest resources before submission", test_guest_stream_is_revalidated_before_scene_submission},
        {"GXM malformed target and lifecycle", test_malformed_render_target_and_lifecycle_order_are_rejected}
    };

    unsigned passed = 0U;
    for (const auto& [name, test] : tests) {
        try {
            test();
            ++passed;
            std::cout << "[PASS] " << name << '\n';
        } catch (const std::exception& error) {
            std::cerr << "[FAIL] " << name << ": " << error.what() << '\n';
            return 1;
        }
    }
    std::cout << passed << "/" << tests.size() << " tests passed\n";
    return 0;
}
