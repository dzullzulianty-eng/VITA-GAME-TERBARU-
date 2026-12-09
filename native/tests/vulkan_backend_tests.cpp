#include "vitabru/gxm/vulkan_backend.hpp"

#include <cmath>
#include <cstdlib>
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

using namespace vitabru::gxm;

namespace {
struct Failure : std::runtime_error { using std::runtime_error::runtime_error; };
#define CHECK(value) do { if (!(value)) throw Failure(std::string("failed: ") + #value + " at line " + std::to_string(__LINE__)); } while (false)

void scaled_resolution_uses_requested_point_seven_five_scale() {
    const auto resolution = calculate_vulkan_scaled_resolution(
        960U, 544U, 0.75F, 8192U, 1024ULL * 1024ULL);
    CHECK(resolution.width == 720U);
    CHECK(resolution.height == 408U);
    CHECK(std::abs(resolution.effective_scale - 0.75F) < 0.0001F);
    CHECK(static_cast<std::uint64_t>(resolution.width) * resolution.height == 293760ULL);
}

void scaled_resolution_clamps_dimension_and_pixel_budget() {
    const auto dimension_limited = calculate_vulkan_scaled_resolution(
        4096U, 2048U, 0.75F, 1024U, 1024ULL * 1024ULL);
    CHECK(dimension_limited.width <= 1024U);
    CHECK(dimension_limited.height <= 1024U);
    CHECK(static_cast<std::uint64_t>(dimension_limited.width) * dimension_limited.height <= 1024ULL * 1024ULL);

    const auto pixel_limited = calculate_vulkan_scaled_resolution(
        1920U, 1080U, 0.75F, 8192U, 100000ULL);
    CHECK(pixel_limited.width != 0U);
    CHECK(pixel_limited.height != 0U);
    CHECK(static_cast<std::uint64_t>(pixel_limited.width) * pixel_limited.height <= 100000ULL);
}

void scaled_resolution_rejects_invalid_inputs() {
    CHECK(calculate_vulkan_scaled_resolution(0U, 544U, 0.75F, 4096U, 1024U).width == 0U);
    CHECK(calculate_vulkan_scaled_resolution(960U, 544U, 0.0F, 4096U, 1024U).height == 0U);
    CHECK(calculate_vulkan_scaled_resolution(960U, 544U, NAN, 4096U, 1024U).height == 0U);
    CHECK(calculate_vulkan_scaled_resolution(960U, 544U, 0.75F, 0U, 1024U).height == 0U);
}

void backend_rejects_missing_borrowed_device_handles() {
    VulkanBackend backend({});
    CHECK(backend.initialize({}) == Error::InvalidValue);
    CHECK(backend.last_error().find("physical device") != std::string::npos);
}

void vulkan_driver_executes_offscreen_clear_scene_when_available() {
    if (std::getenv("VITABRU_SKIP_VULKAN_DRIVER_SMOKE") != nullptr) {
        std::cout << "[SKIP] Vulkan loader/driver smoke test disabled for sanitizer run\\n";
        return;
    }
    VkApplicationInfo application{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    application.pApplicationName = "VitaBru Vulkan backend tests";
    application.applicationVersion = 1U;
    application.pEngineName = "VitaBru";
    application.engineVersion = 1U;
    application.apiVersion = VK_API_VERSION_1_0;

    VkInstanceCreateInfo instance_info{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    instance_info.pApplicationInfo = &application;
    VkInstance instance = VK_NULL_HANDLE;
    if (vkCreateInstance(&instance_info, nullptr, &instance) != VK_SUCCESS) {
        std::cout << "[SKIP] Vulkan loader has no usable instance\n";
        return;
    }

    std::uint32_t physical_count = 0U;
    VkResult result = vkEnumeratePhysicalDevices(instance, &physical_count, nullptr);
    if (result != VK_SUCCESS || physical_count == 0U) {
        std::cout << "[SKIP] No Vulkan physical device is installed\n";
        vkDestroyInstance(instance, nullptr);
        return;
    }
    std::vector<VkPhysicalDevice> physical_devices(physical_count);
    result = vkEnumeratePhysicalDevices(instance, &physical_count, physical_devices.data());
    CHECK(result == VK_SUCCESS);

    VkPhysicalDevice selected = VK_NULL_HANDLE;
    std::uint32_t selected_family = 0U;
    for (const auto physical : physical_devices) {
        std::uint32_t family_count = 0U;
        vkGetPhysicalDeviceQueueFamilyProperties(physical, &family_count, nullptr);
        std::vector<VkQueueFamilyProperties> families(family_count);
        vkGetPhysicalDeviceQueueFamilyProperties(physical, &family_count, families.data());
        for (std::uint32_t i = 0U; i < family_count; ++i) {
            if ((families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) != 0U &&
                families[i].queueCount != 0U) {
                selected = physical;
                selected_family = i;
                break;
            }
        }
        if (selected != VK_NULL_HANDLE) break;
    }
    if (selected == VK_NULL_HANDLE) {
        std::cout << "[SKIP] No graphics-capable Vulkan queue was found\n";
        vkDestroyInstance(instance, nullptr);
        return;
    }

    VkPhysicalDeviceProperties selected_properties{};
    vkGetPhysicalDeviceProperties(selected, &selected_properties);
    std::cout << "[INFO] Vulkan device: " << selected_properties.deviceName << '\\n';

    const float priority = 1.0F;
    VkDeviceQueueCreateInfo queue_info{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    queue_info.queueFamilyIndex = selected_family;
    queue_info.queueCount = 1U;
    queue_info.pQueuePriorities = &priority;
    VkDeviceCreateInfo device_info{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    device_info.queueCreateInfoCount = 1U;
    device_info.pQueueCreateInfos = &queue_info;

    VkDevice device = VK_NULL_HANDLE;
    result = vkCreateDevice(selected, &device_info, nullptr, &device);
    if (result != VK_SUCCESS) {
        std::cout << "[SKIP] Vulkan software/hardware device creation is unavailable\n";
        vkDestroyInstance(instance, nullptr);
        return;
    }

    VkQueue queue = VK_NULL_HANDLE;
    vkGetDeviceQueue(device, selected_family, 0U, &queue);
    VkCommandPoolCreateInfo pool_info{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pool_info.queueFamilyIndex = selected_family;
    pool_info.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
    VkCommandPool pool = VK_NULL_HANDLE;
    result = vkCreateCommandPool(device, &pool_info, nullptr, &pool);
    CHECK(result == VK_SUCCESS);

    VulkanDeviceContext context{};
    context.physical_device = selected;
    context.device = device;
    context.graphics_queue = queue;
    context.graphics_queue_family = selected_family;
    context.command_pool = pool;

    {
        vitabru::armv7::PhysicalMemory guest_physical;
        vitabru::armv7::VirtualMemory guest_memory(guest_physical);
        VulkanBackend backend(context);
        CHECK(backend.initialize({}) == Error::None);
        CHECK(backend.create_context(1U, {}) == Error::None);
        RenderTargetInfo target_info{};
        target_info.width = 960U;
        target_info.height = 544U;
        CHECK(backend.create_render_target(1U, target_info) == Error::None);
        const auto resolution = backend.target_resolution(1U);
        CHECK(resolution.width == 720U);
        CHECK(resolution.height == 408U);

        ScenePacket scene{};
        scene.context_handle = 1U;
        scene.render_target_handle = 1U;
        CHECK(backend.submit_scene(scene, guest_memory) == Error::None);
        CHECK(backend.stats().submitted_scenes == 1U);
        CHECK(backend.destroy_render_target(1U) == Error::None);
        CHECK(backend.destroy_context(1U) == Error::None);
        CHECK(backend.terminate() == Error::None);
    }

    CHECK(vkDeviceWaitIdle(device) == VK_SUCCESS);
    vkDestroyCommandPool(device, pool, nullptr);
    vkDestroyDevice(device, nullptr);
    vkDestroyInstance(instance, nullptr);
}
} // namespace

int main() {
    const std::vector<std::pair<const char*, void(*)()>> tests{
        {"0.75x scaled resolution", scaled_resolution_uses_requested_point_seven_five_scale},
        {"resolution dimension and pixel limits", scaled_resolution_clamps_dimension_and_pixel_budget},
        {"invalid scale inputs", scaled_resolution_rejects_invalid_inputs},
        {"missing Vulkan device handles", backend_rejects_missing_borrowed_device_handles},
        {"Vulkan offscreen clear submission", vulkan_driver_executes_offscreen_clear_scene_when_available}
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
