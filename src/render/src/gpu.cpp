#include "gpu.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <thread>

#include <glm/common.hpp>
#include <glm/geometric.hpp>

#include <volk.h>

#include "trace_spirv.h"  // kTraceSpirv: shaders/trace.comp, compiled at build time

namespace shapeword::render::detail {
namespace {

// ---- the ray index the shader walks: a binary tree, each node's left child right after it ----

struct BuildNode {
    glm::vec3 min, max;
    std::uint32_t first_or_right;  // leaf: first triangle; inner: the right child
    std::uint32_t count;           // triangles in a leaf; 0 inside
};

class TreeBuilder {
public:
    // Over the triangles numbered in `chosen`.
    TreeBuilder(const std::vector<GpuTriangle>& triangles, std::vector<std::uint32_t> chosen) : chosen_(std::move(chosen)) {
        const std::size_t count = chosen_.size();
        order_.resize(count);
        centers_.resize(count);
        lo_.resize(count);
        hi_.resize(count);
        for (std::size_t i = 0; i < count; ++i) {
            order_[i] = static_cast<std::uint32_t>(i);
            const GpuTriangle& t = triangles[chosen_[i]];
            lo_[i] = glm::min(glm::min(t.corner[0], t.corner[1]), t.corner[2]);
            hi_[i] = glm::max(glm::max(t.corner[0], t.corner[1]), t.corner[2]);
            centers_[i] = 0.5f * (lo_[i] + hi_[i]);
        }
        nodes_.reserve(2 * count + 1);
        if (count > 0) build(0, static_cast<std::uint32_t>(count), 0);
        for (std::uint32_t& i : order_) i = chosen_[i];
    }
    const std::vector<BuildNode>& nodes() const { return nodes_; }
    const std::vector<std::uint32_t>& order() const { return order_; }

private:
    static float area(const glm::vec3& lo, const glm::vec3& hi) {
        const glm::vec3 d = glm::max(hi - lo, glm::vec3(0.0f));
        return d.x * d.y + d.y * d.z + d.z * d.x;
    }

    std::uint32_t build(std::uint32_t begin, std::uint32_t end, int depth) {
        const auto index = static_cast<std::uint32_t>(nodes_.size());
        nodes_.push_back({});
        glm::vec3 lo(std::numeric_limits<float>::max()), hi(-std::numeric_limits<float>::max());
        glm::vec3 clo = lo, chi = hi;
        for (std::uint32_t i = begin; i < end; ++i) {
            lo = glm::min(lo, lo_[order_[i]]);
            hi = glm::max(hi, hi_[order_[i]]);
            clo = glm::min(clo, centers_[order_[i]]);
            chi = glm::max(chi, centers_[order_[i]]);
        }
        nodes_[index].min = lo;
        nodes_[index].max = hi;
        const std::uint32_t count = end - begin;
        const auto leaf = [&] {
            nodes_[index].first_or_right = begin;
            nodes_[index].count = count;
            return index;
        };
        if (count <= 2 || depth >= 56) return leaf();

        // Binned surface area heuristic over the longest axis of the centers.
        constexpr int kBins = 16;
        const glm::vec3 extent = chi - clo;
        const int axis = extent.x >= extent.y && extent.x >= extent.z ? 0 : (extent.y >= extent.z ? 1 : 2);
        if (!(extent[axis] > 1e-12f)) {
            if (count <= 8) return leaf();
            // Every center in one place: split the list in half.
            const std::uint32_t middle = begin + count / 2;
            build(begin, middle, depth + 1);
            nodes_[index].first_or_right = build(middle, end, depth + 1);
            nodes_[index].count = 0;
            return index;
        }
        struct Bin {
            glm::vec3 lo{std::numeric_limits<float>::max()}, hi{-std::numeric_limits<float>::max()};
            std::uint32_t count = 0;
        };
        std::array<Bin, kBins> bins{};
        const float scale = kBins / extent[axis];
        const auto bin_of = [&](std::uint32_t t) {
            return std::clamp(static_cast<int>((centers_[t][axis] - clo[axis]) * scale), 0, kBins - 1);
        };
        for (std::uint32_t i = begin; i < end; ++i) {
            Bin& b = bins[static_cast<std::size_t>(bin_of(order_[i]))];
            b.lo = glm::min(b.lo, lo_[order_[i]]);
            b.hi = glm::max(b.hi, hi_[order_[i]]);
            ++b.count;
        }
        std::array<float, kBins> left_cost{};
        {
            glm::vec3 l = bins[0].lo, h = bins[0].hi;
            std::uint32_t n = 0;
            for (int k = 0; k < kBins - 1; ++k) {
                l = glm::min(l, bins[static_cast<std::size_t>(k)].lo);
                h = glm::max(h, bins[static_cast<std::size_t>(k)].hi);
                n += bins[static_cast<std::size_t>(k)].count;
                left_cost[static_cast<std::size_t>(k)] = n > 0 ? area(l, h) * static_cast<float>(n) : 0.0f;
            }
        }
        float best = std::numeric_limits<float>::max();
        int split = -1;
        {
            glm::vec3 l = bins[kBins - 1].lo, h = bins[kBins - 1].hi;
            std::uint32_t n = 0;
            for (int k = kBins - 1; k > 0; --k) {
                l = glm::min(l, bins[static_cast<std::size_t>(k)].lo);
                h = glm::max(h, bins[static_cast<std::size_t>(k)].hi);
                n += bins[static_cast<std::size_t>(k)].count;
                const float cost = left_cost[static_cast<std::size_t>(k - 1)] + (n > 0 ? area(l, h) * static_cast<float>(n) : 0.0f);
                if (n > 0 && n < count && cost < best) {
                    best = cost;
                    split = k;
                }
            }
        }
        const float leaf_cost = area(lo, hi) * static_cast<float>(count);
        if (split < 0 || (count <= 4 && best >= leaf_cost)) {
            if (count <= 8) return leaf();
            split = -1;
        }
        std::uint32_t middle;
        if (split >= 0) {
            middle = static_cast<std::uint32_t>(std::partition(order_.begin() + begin, order_.begin() + end,
                                                               [&](std::uint32_t t) { return bin_of(t) < split; }) -
                                                order_.begin());
        } else {
            middle = begin + count / 2;
            std::nth_element(order_.begin() + begin, order_.begin() + middle, order_.begin() + end,
                             [&](std::uint32_t a, std::uint32_t b) { return centers_[a][axis] < centers_[b][axis]; });
        }
        if (middle == begin || middle == end) middle = begin + count / 2;
        build(begin, middle, depth + 1);
        const std::uint32_t right = build(middle, end, depth + 1);
        nodes_[index].first_or_right = right;
        nodes_[index].count = 0;
        return index;
    }

    std::vector<std::uint32_t> chosen_;
    std::vector<std::uint32_t> order_;
    std::vector<glm::vec3> centers_, lo_, hi_;
    std::vector<BuildNode> nodes_;
};

std::uint32_t bits(float f) {
    std::uint32_t u;
    std::memcpy(&u, &f, sizeof u);
    return u;
}

// What the shader reads and writes: parameters, ray index, triangles, records, sums, pictures.
constexpr std::size_t kBuffers = 6;

glm::uvec4 record(const glm::vec3& v, std::uint32_t w) { return {bits(v.x), bits(v.y), bits(v.z), w}; }

// What the shader is told for each dispatch, as it reads it (see trace.comp: Push). Every card takes
// at least 128 bytes.
struct Push {
    std::uint32_t sample, first_row, rows, root;
    std::uint32_t volume_root, first_cdf, emitters;
    float emitter_total;
    glm::vec4 eye, axis_x, axis_y, axis_z;
};
static_assert(sizeof(Push) == 96);

// Adds a ray index over `triangles` to the buffers and returns its first node for each moment. What
// stands still has one index. What moves has one for each moment, under a node that joins it to the
// still one: the shader starts at that node and needs to know no more about motion.
std::vector<std::uint32_t> add_index(const std::vector<GpuTriangle>& triangles, std::size_t moments, std::vector<glm::uvec4>& nodes,
                                     std::vector<glm::uvec4>& tris, std::vector<std::uint32_t>* new_number) {
    std::vector<std::vector<std::uint32_t>> groups(moments + 1);  // the last: what stands still
    std::size_t moving = 0;
    for (std::size_t i = 0; i < triangles.size(); ++i) {
        const bool still = triangles[i].moment == kEveryMoment;
        groups[still ? moments : triangles[i].moment].push_back(static_cast<std::uint32_t>(i));
        moving += still ? 0u : 1u;
    }
    std::vector<std::unique_ptr<TreeBuilder>> trees(groups.size());
    std::atomic<std::size_t> next{0};
    const auto work = [&] {
        for (std::size_t k; (k = next.fetch_add(1)) < groups.size();) trees[k] = std::make_unique<TreeBuilder>(triangles, std::move(groups[k]));
    };
    {
        std::vector<std::thread> helpers;
        const std::size_t threads = moving > 20000 ? std::min<std::size_t>(std::max(1u, std::thread::hardware_concurrency()), groups.size()) : 1;
        for (std::size_t k = 1; k < threads; ++k) helpers.emplace_back(work);
        work();
        for (std::thread& t : helpers) t.join();
    }
    if (new_number != nullptr) new_number->assign(triangles.size(), 0u);
    const auto here = [&] { return static_cast<std::uint32_t>(nodes.size() / 2); };
    const auto add = [&](const TreeBuilder& tree) {
        const std::uint32_t root = here(), first = static_cast<std::uint32_t>(tris.size() / 6);
        for (const BuildNode& n : tree.nodes()) {
            nodes.push_back(record(n.min, n.first_or_right + (n.count > 0 ? first : root)));
            nodes.push_back(record(n.max, n.count));
        }
        for (const std::uint32_t i : tree.order()) {
            const GpuTriangle& t = triangles[i];
            if (new_number != nullptr) (*new_number)[i] = static_cast<std::uint32_t>(tris.size() / 6);
            tris.push_back(record(t.corner[0], t.object | (t.glass ? 0x80000000u : 0u)));
            tris.push_back(record(t.corner[1] - t.corner[0], t.corners));
            tris.push_back(record(t.corner[2] - t.corner[0], static_cast<std::uint32_t>(t.emitter)));
            for (int k = 0; k < 3; ++k) tris.push_back(record(t.normal[k], k == 0 ? t.number : 0u));
        }
        return root;
    };
    const TreeBuilder& still = *trees[moments];
    std::uint32_t still_root = here();
    if (!still.nodes().empty()) {
        add(still);
    } else {  // nothing to hit: a leaf holding one triangle of no size, which no ray meets
        nodes.push_back(record(glm::vec3(0.0f), static_cast<std::uint32_t>(tris.size() / 6)));
        nodes.push_back(record(glm::vec3(0.0f), 1u));
        tris.insert(tris.end(), 6, glm::uvec4(0u));
    }
    std::vector<std::uint32_t> roots(moments, still_root);
    for (std::size_t k = 0; k < moments; ++k) {
        const TreeBuilder& tree = *trees[k];
        if (tree.nodes().empty()) continue;
        if (still.nodes().empty()) {
            roots[k] = add(tree);
            continue;
        }
        // The joining node: its first child, this moment's index, comes right after it.
        roots[k] = here();
        const BuildNode &a = tree.nodes()[0], &b = still.nodes()[0];
        nodes.push_back(record(glm::min(a.min, b.min), still_root));
        nodes.push_back(record(glm::max(a.max, b.max), 0u));
        add(tree);
    }
    return roots;
}

// ---- Vulkan ----

struct Loader {
    bool ok = false;
    Loader() { ok = volkInitialize() == VK_SUCCESS; }
};

bool vulkan_loaded() {
    static const Loader loader;
    return loader.ok;
}

void check(VkResult r, const char* what) {
    if (r != VK_SUCCESS) throw std::runtime_error(std::string(what) + " failed (Vulkan error " + std::to_string(static_cast<int>(r)) + ")");
}

VkInstance make_instance() {
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.pApplicationName = "Shapeword";
    app.pEngineName = "Shapeword";
    app.apiVersion = VK_API_VERSION_1_1;
    VkInstanceCreateInfo info{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    info.pApplicationInfo = &app;
#ifdef __APPLE__
    // MoltenVK is a portability driver: it is only listed when asked for.
    const char* extensions[] = {"VK_KHR_portability_enumeration"};
    info.flags |= 0x00000001;  // VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR
    info.enabledExtensionCount = 1;
    info.ppEnabledExtensionNames = extensions;
#endif
    VkInstance instance = VK_NULL_HANDLE;
    if (vkCreateInstance(&info, nullptr, &instance) != VK_SUCCESS) {
#ifdef __APPLE__
        info.flags = 0;
        info.enabledExtensionCount = 0;
        if (vkCreateInstance(&info, nullptr, &instance) != VK_SUCCESS) return VK_NULL_HANDLE;
#else
        return VK_NULL_HANDLE;
#endif
    }
    volkLoadInstanceOnly(instance);
    return instance;
}

std::vector<VkPhysicalDevice> physical_devices(VkInstance instance) {
    std::uint32_t count = 0;
    if (vkEnumeratePhysicalDevices(instance, &count, nullptr) != VK_SUCCESS || count == 0) return {};
    std::vector<VkPhysicalDevice> devices(count);
    if (vkEnumeratePhysicalDevices(instance, &count, devices.data()) != VK_SUCCESS) return {};
    devices.resize(count);
    return devices;
}

int compute_family(VkPhysicalDevice device) {
    std::uint32_t count = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(device, &count, nullptr);
    std::vector<VkQueueFamilyProperties> families(count);
    vkGetPhysicalDeviceQueueFamilyProperties(device, &count, families.data());
    for (std::uint32_t i = 0; i < count; ++i) {
        if (families[i].queueFlags & VK_QUEUE_COMPUTE_BIT) return static_cast<int>(i);
    }
    return -1;
}

class VulkanTracer final : public GpuTracer {
public:
    VulkanTracer() = default;
    ~VulkanTracer() override {
        if (device_ != VK_NULL_HANDLE) {
            vkDeviceWaitIdle(device_);
            if (fence_) vkDestroyFence(device_, fence_, nullptr);
            if (pool_) vkDestroyCommandPool(device_, pool_, nullptr);
            if (pipeline_) vkDestroyPipeline(device_, pipeline_, nullptr);
            if (layout_) vkDestroyPipelineLayout(device_, layout_, nullptr);
            if (descriptor_pool_) vkDestroyDescriptorPool(device_, descriptor_pool_, nullptr);
            if (set_layout_) vkDestroyDescriptorSetLayout(device_, set_layout_, nullptr);
            if (shader_) vkDestroyShaderModule(device_, shader_, nullptr);
            for (Buffer& b : buffers_) free_buffer(b);
            free_buffer(readback_);
            vkDestroyDevice(device_, nullptr);
        }
        if (instance_ != VK_NULL_HANDLE) vkDestroyInstance(instance_, nullptr);
    }

    // Throws std::runtime_error with the reason when the scene cannot go on this machine's GPU.
    void open(GpuScene scene, int width, int height) {
        if (!vulkan_loaded()) throw std::runtime_error("this machine has no Vulkan driver");
        instance_ = make_instance();
        if (instance_ == VK_NULL_HANDLE) throw std::runtime_error("Vulkan would not start");
        // The best card: a separate one, then built-in graphics, then anything else (a software
        // renderer such as lavapipe last).
        const auto rank = [](VkPhysicalDeviceType t) {
            switch (t) {
                case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU: return 0;
                case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU: return 1;
                case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU: return 2;
                case VK_PHYSICAL_DEVICE_TYPE_CPU: return 3;
                default: return 4;
            }
        };
        int best = 99;
        for (VkPhysicalDevice d : physical_devices(instance_)) {
            VkPhysicalDeviceProperties p;
            vkGetPhysicalDeviceProperties(d, &p);
            if (p.apiVersion < VK_API_VERSION_1_1 || compute_family(d) < 0) continue;
            if (rank(p.deviceType) < best) {
                best = rank(p.deviceType);
                physical_ = d;
                properties_ = p;
            }
        }
        if (physical_ == VK_NULL_HANDLE) throw std::runtime_error("no Vulkan device can run compute shaders here");
        name_ = properties_.deviceName;
        family_ = static_cast<std::uint32_t>(compute_family(physical_));

        const float priority = 1.0f;
        VkDeviceQueueCreateInfo queue{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
        queue.queueFamilyIndex = family_;
        queue.queueCount = 1;
        queue.pQueuePriorities = &priority;
        VkDeviceCreateInfo info{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
        info.queueCreateInfoCount = 1;
        info.pQueueCreateInfos = &queue;
        check(vkCreateDevice(physical_, &info, nullptr, &device_), "creating the Vulkan device");
        volkLoadDevice(device_);
        vkGetDeviceQueue(device_, family_, 0, &queue_);

        // The ray index, and the triangles in its order (emitters re-pointed to the new numbers); after
        // it, in the same buffers, the index of the volumes' surfaces.
        std::vector<glm::uvec4> nodes, tris;
        nodes.reserve(4 * (scene.triangles.size() + scene.volume_triangles.size()) + 2);
        tris.reserve(6 * (scene.triangles.size() + scene.volume_triangles.size()) + 6);
        moments_ = scene.moments;
        std::vector<std::uint32_t> new_number;
        roots_ = add_index(scene.triangles, moments_.size(), nodes, tris, &new_number);
        volume_roots_ = scene.volume_triangles.empty() ? roots_ : add_index(scene.volume_triangles, moments_.size(), nodes, tris, nullptr);
        for (const std::uint32_t slot : scene.emitter_triangle_slots) scene.data[slot].w = new_number[scene.data[slot].w];
        if (scene.data.empty()) scene.data.emplace_back(0u);
        if (scene.texels.empty()) scene.texels.push_back(0u);
        if (properties_.limits.maxPerStageDescriptorStorageBuffers < kBuffers - 1) throw std::runtime_error("this card takes too few buffers");

        const std::size_t pixels = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
        const std::size_t blocks = static_cast<std::size_t>(scene.params.size.z) * ((static_cast<std::size_t>(height) + 7) / 8);
        pixels_ = pixels;
        blocks_ = blocks;
        width_ = width;
        height_ = height;
        const VkDeviceSize sizes[kBuffers] = {sizeof(GpuParams), nodes.size() * sizeof(glm::uvec4), tris.size() * sizeof(glm::uvec4),
                                       scene.data.size() * sizeof(glm::uvec4), (kSums * pixels + blocks) * sizeof(glm::vec4),
                                       scene.texels.size() * sizeof(std::uint32_t)};
        for (std::size_t i = 1; i < kBuffers; ++i) {
            if (sizes[i] > properties_.limits.maxStorageBufferRange) {
                throw std::runtime_error("the scene is too big for this card's buffers (" + std::to_string(sizes[i] >> 20) + " MB in one)");
            }
        }
        // The scene in the card's own memory (on a separate card, reading the processor's memory for
        // every node of the ray index would be slow), filled once from a staging copy; the sums
        // there too, read back once per pass.
        buffers_[0] = make_buffer(sizes[0], VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, Memory::Upload);
        std::memcpy(buffers_[0].mapped, &scene.params, sizeof(GpuParams));
        for (std::size_t i = 1; i < kBuffers; ++i) {
            const VkBufferUsageFlags usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                                             (i == 4 ? VK_BUFFER_USAGE_TRANSFER_SRC_BIT : 0u);
            buffers_[i] = make_buffer(sizes[i], usage, Memory::Device);
        }
        readback_ = make_buffer(kSums * pixels * sizeof(glm::vec4), VK_BUFFER_USAGE_TRANSFER_DST_BIT, Memory::Readback);
        make_commands();
        {
            Buffer staging = make_buffer(sizes[1] + sizes[2] + sizes[3] + sizes[5], VK_BUFFER_USAGE_TRANSFER_SRC_BIT, Memory::Upload);
            auto* bytes = static_cast<std::uint8_t*>(staging.mapped);
            std::memcpy(bytes, nodes.data(), static_cast<std::size_t>(sizes[1]));
            std::memcpy(bytes + sizes[1], tris.data(), static_cast<std::size_t>(sizes[2]));
            std::memcpy(bytes + sizes[1] + sizes[2], scene.data.data(), static_cast<std::size_t>(sizes[3]));
            std::memcpy(bytes + sizes[1] + sizes[2] + sizes[3], scene.texels.data(), static_cast<std::size_t>(sizes[5]));
            submit([&](VkCommandBuffer c) {
                VkDeviceSize offset = 0;
                for (const std::size_t i : {1, 2, 3, 5}) {
                    const VkBufferCopy region{offset, 0, sizes[i]};
                    vkCmdCopyBuffer(c, staging.buffer, buffers_[i].buffer, 1, &region);
                    offset += sizes[i];
                }
                vkCmdFillBuffer(c, buffers_[4].buffer, 0, VK_WHOLE_SIZE, 0u);
                barrier(c, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                        VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
            });
            free_buffer(staging);
        }

        // The shader and what it reads.
        VkShaderModuleCreateInfo module{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        module.codeSize = sizeof(kTraceSpirv);
        module.pCode = kTraceSpirv;
        check(vkCreateShaderModule(device_, &module, nullptr, &shader_), "loading the shader");
        std::array<VkDescriptorSetLayoutBinding, kBuffers> bindings{};
        for (std::uint32_t i = 0; i < kBuffers; ++i) {
            bindings[i].binding = i;
            bindings[i].descriptorType = i == 0 ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            bindings[i].descriptorCount = 1;
            bindings[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
        }
        VkDescriptorSetLayoutCreateInfo set_info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        set_info.bindingCount = static_cast<std::uint32_t>(kBuffers);
        set_info.pBindings = bindings.data();
        check(vkCreateDescriptorSetLayout(device_, &set_info, nullptr, &set_layout_), "describing the buffers");
        VkPushConstantRange push{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(Push)};
        VkPipelineLayoutCreateInfo layout_info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        layout_info.setLayoutCount = 1;
        layout_info.pSetLayouts = &set_layout_;
        layout_info.pushConstantRangeCount = 1;
        layout_info.pPushConstantRanges = &push;
        check(vkCreatePipelineLayout(device_, &layout_info, nullptr, &layout_), "laying out the pipeline");
        VkComputePipelineCreateInfo pipeline{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        pipeline.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
        pipeline.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        pipeline.stage.module = shader_;
        pipeline.stage.pName = "main";
        // Node materials, pictures, see-through surfaces, subsurface scattering, fog and volumes are compiled in only for scenes that have them, node
        // materials with room for the registers they use, in steps so that the driver's stored shaders are found again.
        std::uint32_t registers = 8;
        if (scene.graph_registers > 0) {
            registers = 32;
            while (registers < scene.graph_registers) registers *= 2;
        }
        // Room for every crossing and the fog, for a path's own ray and for a shadow ray.
        std::uint32_t slots = 1;
        if (scene.crossings > 0) {
            slots = 8;
            while (slots < scene.crossings + 1) slots *= 2;
        }
        rows_ = (scene.media & 4u) != 0 ? 64 : height;
        const std::uint32_t constants[7] = {registers, scene.graph_registers > 0 ? VK_TRUE : VK_FALSE, scene.pictures ? VK_TRUE : VK_FALSE, scene.cutouts,
                                            scene.subsurface ? VK_TRUE : VK_FALSE, scene.media, 2 * slots};
        VkSpecializationMapEntry entries[7];
        for (std::uint32_t i = 0; i < 7; ++i) entries[i] = {i, i * static_cast<std::uint32_t>(sizeof(std::uint32_t)), sizeof(std::uint32_t)};
        const VkSpecializationInfo specialization{7, entries, sizeof constants, constants};
        pipeline.stage.pSpecializationInfo = &specialization;
        pipeline.layout = layout_;
        check(vkCreateComputePipelines(device_, VK_NULL_HANDLE, 1, &pipeline, nullptr, &pipeline_), "compiling the shader");

        const VkDescriptorPoolSize pool_sizes[2] = {{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1}, {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, kBuffers - 1}};
        VkDescriptorPoolCreateInfo pool_info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        pool_info.maxSets = 1;
        pool_info.poolSizeCount = 2;
        pool_info.pPoolSizes = pool_sizes;
        check(vkCreateDescriptorPool(device_, &pool_info, nullptr, &descriptor_pool_), "making the descriptor pool");
        VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        alloc.descriptorPool = descriptor_pool_;
        alloc.descriptorSetCount = 1;
        alloc.pSetLayouts = &set_layout_;
        check(vkAllocateDescriptorSets(device_, &alloc, &set_), "allocating the descriptors");
        std::array<VkDescriptorBufferInfo, kBuffers> infos{};
        std::array<VkWriteDescriptorSet, kBuffers> writes{};
        for (std::uint32_t i = 0; i < kBuffers; ++i) {
            infos[i] = {buffers_[i].buffer, 0, VK_WHOLE_SIZE};
            writes[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            writes[i].dstSet = set_;
            writes[i].dstBinding = i;
            writes[i].descriptorCount = 1;
            writes[i].descriptorType = bindings[i].descriptorType;
            writes[i].pBufferInfo = &infos[i];
        }
        vkUpdateDescriptorSets(device_, kBuffers, writes.data(), 0, nullptr);
    }

    void run(std::uint32_t sample, std::size_t moment, const std::vector<std::uint8_t>& active) override {
        const GpuMoment& now = moments_[moment];
        Push push{sample, 0u, 0u, roots_[moment], volume_roots_[moment], now.first_cdf, now.emitters, now.emitter_total, now.eye, now.axis_x, now.axis_y, now.axis_z};
        flags_.assign(blocks_, glm::vec4(0.0f));
        for (std::size_t b = 0; b < blocks_ && b < active.size(); ++b) flags_[b] = glm::vec4(active[b] ? 1.0f : 0.0f);
        // As many rows at a time as the card does quickly: the system takes one that works too long
        // without a pause for hung and resets it.
        for (int y0 = 0; y0 < height_;) {
            const int y1 = std::min(y0 + rows_, height_);
            const auto start = std::chrono::steady_clock::now();
            submit([&](VkCommandBuffer c) {
                // The last sums are written before this adds to them.
                barrier(c, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                        VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
                if (y0 == 0) {
                    // Which blocks still take samples, after the sums (in pieces: an update holds 64 KB at most).
                    const VkDeviceSize base = kSums * pixels_ * sizeof(glm::vec4), total = blocks_ * sizeof(glm::vec4);
                    for (VkDeviceSize done = 0; done < total; done += 65536) {
                        const VkDeviceSize n = std::min<VkDeviceSize>(65536, total - done);
                        vkCmdUpdateBuffer(c, buffers_[4].buffer, base + done, n, reinterpret_cast<const std::uint8_t*>(flags_.data()) + done);
                    }
                    barrier(c, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
                }
                vkCmdBindPipeline(c, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline_);
                vkCmdBindDescriptorSets(c, VK_PIPELINE_BIND_POINT_COMPUTE, layout_, 0, 1, &set_, 0, nullptr);
                constexpr int kBand = 64;
                for (int y = y0; y < y1; y += kBand) {
                    push.first_row = static_cast<std::uint32_t>(y);
                    push.rows = static_cast<std::uint32_t>(std::min(kBand, y1 - y));
                    vkCmdPushConstants(c, layout_, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof push, &push);
                    vkCmdDispatch(c, (static_cast<std::uint32_t>(width_) + 7) / 8, (push.rows + 7) / 8, 1);
                }
            });
            const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
            if (seconds > 0.4) rows_ = std::max((y1 - y0) / 16 * 8, 8);
            else if (seconds < 0.1 && rows_ < height_) rows_ *= 2;
            y0 = y1;
        }
    }

    const glm::vec4* sums() override {
        submit([&](VkCommandBuffer c) {
            barrier(c, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
            const VkBufferCopy region{0, 0, kSums * pixels_ * sizeof(glm::vec4)};
            vkCmdCopyBuffer(c, buffers_[4].buffer, readback_.buffer, 1, &region);
            barrier(c, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_HOST_BIT, VK_ACCESS_HOST_READ_BIT);
        });
        if (!readback_coherent_) {
            const VkMappedMemoryRange range{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE, nullptr, readback_.memory, 0, VK_WHOLE_SIZE};
            vkInvalidateMappedMemoryRanges(device_, 1, &range);
        }
        return static_cast<const glm::vec4*>(readback_.mapped);
    }

    std::string device() const override { return name_; }

private:
    struct Buffer {
        VkBuffer buffer = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        void* mapped = nullptr;
    };

    enum class Memory { Device, Upload, Readback };

    // A buffer in the card's own memory (Device), or one the processor fills (Upload) or reads
    // (Readback). Built-in graphics share the processor's memory, where all three are the same.
    Buffer make_buffer(VkDeviceSize size, VkBufferUsageFlags usage, Memory kind) {
        Buffer b;
        VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        info.size = std::max<VkDeviceSize>(size, 16);
        info.usage = usage;
        info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        check(vkCreateBuffer(device_, &info, nullptr, &b.buffer), "making a buffer");
        VkMemoryRequirements needs;
        vkGetBufferMemoryRequirements(device_, b.buffer, &needs);
        VkPhysicalDeviceMemoryProperties memory;
        vkGetPhysicalDeviceMemoryProperties(physical_, &memory);
        const VkMemoryPropertyFlags host = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        // In order of preference.
        std::vector<VkMemoryPropertyFlags> wants;
        if (kind == Memory::Device) wants = {VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0};
        if (kind == Memory::Upload) wants = {host};
        if (kind == Memory::Readback) wants = {host | VK_MEMORY_PROPERTY_HOST_CACHED_BIT, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT, host};
        int chosen = -1;
        for (std::size_t w = 0; w < wants.size() && chosen < 0; ++w) {
            for (std::uint32_t i = 0; i < memory.memoryTypeCount; ++i) {
                if ((needs.memoryTypeBits & (1u << i)) != 0 && (memory.memoryTypes[i].propertyFlags & wants[w]) == wants[w]) {
                    chosen = static_cast<int>(i);
                    break;
                }
            }
        }
        if (chosen < 0) {
            vkDestroyBuffer(device_, b.buffer, nullptr);
            throw std::runtime_error("the card has no memory for this kind of buffer");
        }
        if (kind == Memory::Readback) readback_coherent_ = (memory.memoryTypes[chosen].propertyFlags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) != 0;
        VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        alloc.allocationSize = needs.size;
        alloc.memoryTypeIndex = static_cast<std::uint32_t>(chosen);
        if (vkAllocateMemory(device_, &alloc, nullptr, &b.memory) != VK_SUCCESS) {
            vkDestroyBuffer(device_, b.buffer, nullptr);
            throw std::runtime_error("the card is out of memory for this scene (" + std::to_string(needs.size >> 20) + " MB)");
        }
        check(vkBindBufferMemory(device_, b.buffer, b.memory, 0), "binding a buffer");
        if (kind != Memory::Device) check(vkMapMemory(device_, b.memory, 0, VK_WHOLE_SIZE, 0, &b.mapped), "mapping a buffer");
        return b;
    }

    void free_buffer(Buffer& b) {
        if (b.mapped) vkUnmapMemory(device_, b.memory);
        if (b.buffer) vkDestroyBuffer(device_, b.buffer, nullptr);
        if (b.memory) vkFreeMemory(device_, b.memory, nullptr);
        b = {};
    }

    void make_commands() {
        VkCommandPoolCreateInfo pool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        pool.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        pool.queueFamilyIndex = family_;
        check(vkCreateCommandPool(device_, &pool, nullptr, &pool_), "making the command pool");
        VkCommandBufferAllocateInfo command{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        command.commandPool = pool_;
        command.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        command.commandBufferCount = 1;
        check(vkAllocateCommandBuffers(device_, &command, &commands_), "allocating the command buffer");
        VkFenceCreateInfo fence{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        check(vkCreateFence(device_, &fence, nullptr, &fence_), "making the fence");
    }

    static void barrier(VkCommandBuffer c, VkPipelineStageFlags from_stage, VkAccessFlags from, VkPipelineStageFlags to_stage, VkAccessFlags to) {
        VkMemoryBarrier b{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        b.srcAccessMask = from;
        b.dstAccessMask = to;
        vkCmdPipelineBarrier(c, from_stage, to_stage, 0, 1, &b, 0, nullptr, 0, nullptr);
    }

    // Records commands, runs them and waits until the card is done.
    template <typename Record>
    void submit(const Record& record) {
        check(vkResetCommandBuffer(commands_, 0), "resetting the commands");
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        check(vkBeginCommandBuffer(commands_, &begin), "recording the commands");
        record(commands_);
        check(vkEndCommandBuffer(commands_), "recording the commands");
        VkSubmitInfo info{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        info.commandBufferCount = 1;
        info.pCommandBuffers = &commands_;
        check(vkQueueSubmit(queue_, 1, &info, fence_), "starting the GPU");
        check(vkWaitForFences(device_, 1, &fence_, VK_TRUE, UINT64_MAX), "waiting for the GPU");
        check(vkResetFences(device_, 1, &fence_), "resetting the fence");
    }

    VkInstance instance_ = VK_NULL_HANDLE;
    VkPhysicalDevice physical_ = VK_NULL_HANDLE;
    VkPhysicalDeviceProperties properties_{};
    VkDevice device_ = VK_NULL_HANDLE;
    VkQueue queue_ = VK_NULL_HANDLE;
    std::uint32_t family_ = 0;
    std::array<Buffer, kBuffers> buffers_{};
    Buffer readback_;
    bool readback_coherent_ = true;
    std::vector<glm::vec4> flags_;
    int rows_ = 0;  // how many the card gets at a time
    VkShaderModule shader_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout set_layout_ = VK_NULL_HANDLE;
    VkPipelineLayout layout_ = VK_NULL_HANDLE;
    VkPipeline pipeline_ = VK_NULL_HANDLE;
    VkDescriptorPool descriptor_pool_ = VK_NULL_HANDLE;
    VkDescriptorSet set_ = VK_NULL_HANDLE;
    VkCommandPool pool_ = VK_NULL_HANDLE;
    VkCommandBuffer commands_ = VK_NULL_HANDLE;
    VkFence fence_ = VK_NULL_HANDLE;
    std::vector<GpuMoment> moments_;
    std::vector<std::uint32_t> roots_, volume_roots_;  // the ray indexes' first nodes at each moment
    std::string name_;
    std::size_t pixels_ = 0, blocks_ = 0;
    int width_ = 0, height_ = 0;
};

}  // namespace

std::unique_ptr<GpuTracer> make_gpu_tracer(GpuScene scene, int width, int height, std::string& why) {
    auto tracer = std::make_unique<VulkanTracer>();
    try {
        tracer->open(std::move(scene), width, height);
    } catch (const std::exception& e) {
        why = e.what();
        return nullptr;
    }
    return tracer;
}

std::vector<std::string> gpu_devices() {
    std::vector<std::string> names;
    if (!vulkan_loaded()) return names;
    VkInstance instance = make_instance();
    if (instance == VK_NULL_HANDLE) return names;
    for (VkPhysicalDevice d : physical_devices(instance)) {
        VkPhysicalDeviceProperties p;
        vkGetPhysicalDeviceProperties(d, &p);
        names.emplace_back(p.deviceName);
    }
    vkDestroyInstance(instance, nullptr);
    return names;
}

}  // namespace shapeword::render::detail
