// headset-app: shows the emulator's headset pictures in a headset of this machine, through OpenXR (SteamVR on a PC; the
// same source is meant for the headset itself). It receives coded pictures (headsetLink.h), decodes them with PyroWave
// on the GPU and hands them to the runtime at the head pose they were drawn for; back go head, gaze and optics.
//   headset-app [--connect host:port] [--eye <largest width>] [--bits <per pixel>] [--no-headset] [--dump file.bmp] [--seconds n]
// --no-headset: no OpenXR; a made-up head turns slowly. For tests.
#include "headsetLink.h"

#include "volk.h"
#include "pyrowave.h"
#define XR_USE_GRAPHICS_API_VULKAN
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <tuple>
#include <vector>
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <timeapi.h>
#else
#include <netdb.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <unistd.h>
using SOCKET = int;
constexpr SOCKET INVALID_SOCKET = -1;
#define closesocket close
#endif

namespace Link = Libs::Vr::Link;
using Clock    = std::chrono::steady_clock;

namespace {

#include "yuv.inc"

std::atomic_bool g_run {true};

double Now() { return std::chrono::duration<double, std::milli>(Clock::now().time_since_epoch()).count(); }

[[noreturn]] void Die(const std::string& why) {
	std::fprintf(stderr, "headset-app: %s\n", why.c_str());
	std::exit(1);
}
void Vk(VkResult r, const char* what) {
	if (r != VK_SUCCESS) { Die(std::string(what) + " failed: VkResult " + std::to_string(r)); }
}

// ---- Poses

XrPosef ToXr(const Link::Pose& p) {
	return {{p.orientation[0], p.orientation[1], p.orientation[2], p.orientation[3]}, {p.position[0], p.position[1], p.position[2]}};
}
Link::Pose FromXr(const XrPosef& p) {
	return {1, {p.orientation.x, p.orientation.y, p.orientation.z, p.orientation.w}, {p.position.x, p.position.y, p.position.z}};
}
XrVector3f Turn(const XrQuaternionf& q, const XrVector3f& v) {
	const XrVector3f t {2 * (q.y * v.z - q.z * v.y), 2 * (q.z * v.x - q.x * v.z), 2 * (q.x * v.y - q.y * v.x)};
	return {v.x + q.w * t.x + q.y * t.z - q.z * t.y, v.y + q.w * t.y + q.z * t.x - q.x * t.z, v.z + q.w * t.z + q.x * t.y - q.y * t.x};
}
// b, given relative to a, in the space a is given in.
XrPosef Compose(const XrPosef& a, const XrPosef& b) {
	const auto &q = a.orientation, &r = b.orientation;
	const auto  p = Turn(q, b.position);
	return {{q.w * r.x + q.x * r.w + q.y * r.z - q.z * r.y, q.w * r.y - q.x * r.z + q.y * r.w + q.z * r.x,
	         q.w * r.z + q.x * r.y - q.y * r.x + q.z * r.w, q.w * r.w - q.x * r.x - q.y * r.y - q.z * r.z},
	        {a.position.x + p.x, a.position.y + p.y, a.position.z + p.z}};
}

// ---- The wire

struct Received {
	Link::Picture        info;
	std::vector<uint8_t> bits;
	double               first = 0, last = 0; // when its first and last bytes came
};

struct Wire {
	std::string      host = "127.0.0.1", port = std::to_string(Link::DEFAULT_PORT);
	Link::Hello      hello;
	SOCKET           socket = INVALID_SOCKET;
	std::mutex       mutex; // the socket's sending side, `latest`, `fresh`, `missed`
	Received         latest;
	bool             fresh  = false;
	uint32_t         missed = 0;
	std::atomic_bool up {false};
	std::thread      thread;

	bool Send(Link::Kind kind, const void* data, uint32_t size) {
		uint8_t      message[sizeof(Link::Header) + 256];
		Link::Header header;
		header.kind = kind;
		header.size = size;
		std::memcpy(message, &header, sizeof(header));
		std::memcpy(message + sizeof(header), data, size);
		std::lock_guard lock(mutex);
		const int       all = static_cast<int>(sizeof(header) + size);
		return socket != INVALID_SOCKET && ::send(socket, reinterpret_cast<const char*>(message), all, 0) == all;
	}
	static bool Read(SOCKET s, void* to, size_t size) {
		for (auto* p = static_cast<char*>(to); size != 0;) {
			const auto n = ::recv(s, p, static_cast<int>(std::min<size_t>(size, 1u << 20)), 0);
			if (n <= 0) { return false; }
			p += n;
			size -= static_cast<size_t>(n);
		}
		return true;
	}
	SOCKET Connect() const {
		addrinfo hints {}, *found = nullptr;
		hints.ai_family   = AF_INET;
		hints.ai_socktype = SOCK_STREAM;
		if (getaddrinfo(host.c_str(), port.c_str(), &hints, &found) != 0) { return INVALID_SOCKET; }
		SOCKET s = ::socket(found->ai_family, found->ai_socktype, found->ai_protocol);
		int    big = 8 << 20, on = 1;
		setsockopt(s, SOL_SOCKET, SO_RCVBUF, reinterpret_cast<const char*>(&big), sizeof(big));
		if (::connect(s, found->ai_addr, static_cast<int>(found->ai_addrlen)) != 0) {
			closesocket(s);
			s = INVALID_SOCKET;
		} else {
			setsockopt(s, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&on), sizeof(on));
		}
		freeaddrinfo(found);
		return s;
	}
	void Main() {
		bool told = false;
		while (g_run) {
			const SOCKET s = Connect();
			if (s == INVALID_SOCKET) {
				if (!told) { std::printf("waiting for the emulator at %s:%s\n", host.c_str(), port.c_str()); told = true; }
				std::this_thread::sleep_for(std::chrono::milliseconds(500));
				continue;
			}
			{ std::lock_guard lock(mutex); socket = s; }
			const bool greeted = Send(Link::Kind::Hello, &hello, sizeof(hello));
			Received   in;
			while (greeted && g_run) {
				Link::Header header;
				if (!Read(s, &header, sizeof(header))) { break; }
				in.first = Now();
				if (header.magic != Link::MAGIC || header.version != Link::VERSION || header.kind != Link::Kind::Picture ||
				    header.size < sizeof(Link::Picture) || header.size > Link::MAX_MESSAGE) {
					std::printf("the other end speaks another version of the link\n");
					break;
				}
				in.bits.resize(header.size - sizeof(Link::Picture));
				if (!Read(s, &in.info, sizeof(in.info)) || !Read(s, in.bits.data(), in.bits.size())) { break; }
				in.last = Now();
				const Link::Received received {in.info.number};
				Send(Link::Kind::Received, &received, sizeof(received));
				if (!up.exchange(true)) { std::printf("connected: %ux%u\n", in.info.width, in.info.height); }
				std::lock_guard lock(mutex);
				missed += fresh ? 1 : 0;
				std::swap(latest, in);
				fresh = true;
			}
			std::lock_guard lock(mutex);
			closesocket(s);
			socket = INVALID_SOCKET;
			if (up.exchange(false)) { std::printf("connection lost\n"); told = false; }
			latest.bits.clear(); // black
			latest.info = {};
			fresh = true;
			if (g_run) { std::this_thread::sleep_for(std::chrono::milliseconds(300)); }
		}
	}
	// The newest picture, if there is one that was not taken yet.
	bool Take(Received& out) {
		std::lock_guard lock(mutex);
		if (!fresh) { return false; }
		fresh = false;
		std::swap(out, latest);
		return true;
	}
	void Stop() {
		{ std::lock_guard lock(mutex); if (socket != INVALID_SOCKET) { ::shutdown(socket, 2); } }
		if (thread.joinable()) { thread.join(); }
	}
};

// ---- The GPU

struct Gpu {
	VkInstance       instance = VK_NULL_HANDLE;
	VkPhysicalDevice physical = VK_NULL_HANDLE;
	VkDevice         device   = VK_NULL_HANDLE;
	uint32_t         family   = 0;
	VkQueue          queue    = VK_NULL_HANDLE;
	VkCommandPool    pool     = VK_NULL_HANDLE;
	VkCommandBuffer  cmd      = VK_NULL_HANDLE;
	VkFence          fence    = VK_NULL_HANDLE;
	// What the device was made with: PyroWave reads it for as long as its device lives.
	std::vector<std::string>   names[2];
	std::vector<const char*>   extensions[2];
	VkApplicationInfo          app {VK_STRUCTURE_TYPE_APPLICATION_INFO};
	VkInstanceCreateInfo       instance_info {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
	VkPhysicalDeviceVulkan13Features f13 {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
	VkPhysicalDeviceVulkan12Features f12 {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, &f13};
	VkPhysicalDeviceVulkan11Features f11 {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES, &f12};
	VkPhysicalDeviceFeatures2        f2 {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &f11};
	float                      priority = 1.0f;
	VkDeviceQueueCreateInfo    queue_info {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
	VkDeviceCreateInfo         device_info {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
	pyrowave_device            pyro = nullptr;

	void Point(int i) { extensions[i].clear(); for (const auto& n: names[i]) { extensions[i].push_back(n.c_str()); } }

	void MakeInstance() {
		Vk(volkInitialize(), "loading Vulkan");
		app.pApplicationName = "headset-app";
		app.apiVersion       = VK_API_VERSION_1_3;
		Point(0);
		instance_info.pApplicationInfo        = &app;
		instance_info.enabledExtensionCount   = static_cast<uint32_t>(extensions[0].size());
		instance_info.ppEnabledExtensionNames = extensions[0].data();
		Vk(vkCreateInstance(&instance_info, nullptr, &instance), "vkCreateInstance");
		volkLoadInstance(instance);
	}
	void PickGpu() { // without a runtime that names one
		uint32_t n = 0;
		vkEnumeratePhysicalDevices(instance, &n, nullptr);
		std::vector<VkPhysicalDevice> all(n);
		vkEnumeratePhysicalDevices(instance, &n, all.data());
		bool discrete = false;
		for (auto p: all) {
			VkPhysicalDeviceProperties props;
			vkGetPhysicalDeviceProperties(p, &props);
			if (props.apiVersion < VK_API_VERSION_1_3) { continue; } // (among them Windows' Direct3D 12 stand-in for the same GPU)
			if (physical == VK_NULL_HANDLE || (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU && !discrete)) {
				physical = p;
				discrete = props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU;
			}
		}
		if (physical == VK_NULL_HANDLE) { Die("no GPU"); }
	}
	void MakeDevice() {
		VkPhysicalDeviceProperties props;
		vkGetPhysicalDeviceProperties(physical, &props);
		std::printf("GPU: %s\n", props.deviceName);
		if (props.apiVersion < VK_API_VERSION_1_3) { Die("the GPU's driver has no Vulkan 1.3"); }
		uint32_t n = 0;
		vkGetPhysicalDeviceQueueFamilyProperties(physical, &n, nullptr);
		std::vector<VkQueueFamilyProperties> families(n);
		vkGetPhysicalDeviceQueueFamilyProperties(physical, &n, families.data());
		constexpr VkQueueFlags need = VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT;
		for (family = 0; family < n && (families[family].queueFlags & need) != need; family++) {}
		if (family == n) { Die("no graphics queue"); }
		vkGetPhysicalDeviceFeatures2(physical, &f2); // all it has, PyroWave picks from them
		f2.features.robustBufferAccess = VK_FALSE;
		queue_info.queueFamilyIndex    = family;
		queue_info.queueCount          = 1;
		queue_info.pQueuePriorities    = &priority;
		Point(1);
		device_info.pNext                   = &f2;
		device_info.queueCreateInfoCount    = 1;
		device_info.pQueueCreateInfos       = &queue_info;
		device_info.enabledExtensionCount   = static_cast<uint32_t>(extensions[1].size());
		device_info.ppEnabledExtensionNames = extensions[1].data();
		Vk(vkCreateDevice(physical, &device_info, nullptr, &device), "vkCreateDevice");
		volkLoadDevice(device);
		vkGetDeviceQueue(device, family, 0, &queue);
		VkCommandPoolCreateInfo pi {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, nullptr, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, family};
		Vk(vkCreateCommandPool(device, &pi, nullptr, &pool), "vkCreateCommandPool");
		VkCommandBufferAllocateInfo ai {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr, pool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1};
		Vk(vkAllocateCommandBuffers(device, &ai, &cmd), "vkAllocateCommandBuffers");
		VkFenceCreateInfo fi {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
		Vk(vkCreateFence(device, &fi, nullptr, &fence), "vkCreateFence");
		pyrowave_device_create_queue_info q {queue, family, 0};
		pyrowave_device_create_info       ci {};
		ci.GetInstanceProcAddr  = vkGetInstanceProcAddr;
		ci.instance             = instance;
		ci.physical_device      = physical;
		ci.device               = device;
		ci.instance_create_info = &instance_info;
		ci.device_create_info   = &device_info;
		ci.queue_info           = &q;
		ci.queue_info_count     = 1;
		if (const auto r = pyrowave_create_device(&ci, &pyro); r != PYROWAVE_SUCCESS) { Die("PyroWave cannot use this GPU: " + std::to_string(r)); }
	}
	uint32_t Memory(uint32_t bits, VkMemoryPropertyFlags want) const {
		VkPhysicalDeviceMemoryProperties m;
		vkGetPhysicalDeviceMemoryProperties(physical, &m);
		for (uint32_t i = 0; i < m.memoryTypeCount; i++) {
			if ((bits >> i & 1u) != 0 && (m.memoryTypes[i].propertyFlags & want) == want) { return i; }
		}
		Die("no fitting memory type");
	}
	void Begin() const {
		VkCommandBufferBeginInfo b {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, nullptr, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
		Vk(vkBeginCommandBuffer(cmd, &b), "vkBeginCommandBuffer");
	}
	void Run() const { // and wait
		Vk(vkEndCommandBuffer(cmd), "vkEndCommandBuffer");
		VkSubmitInfo s {VK_STRUCTURE_TYPE_SUBMIT_INFO};
		s.commandBufferCount = 1;
		s.pCommandBuffers    = &cmd;
		Vk(vkResetFences(device, 1, &fence), "vkResetFences");
		Vk(vkQueueSubmit(queue, 1, &s, fence), "vkQueueSubmit");
		Vk(vkWaitForFences(device, 1, &fence, VK_TRUE, UINT64_MAX), "vkWaitForFences");
	}
	void Barrier(VkImage image, VkImageLayout from, VkImageLayout to, uint32_t layers = 1) const {
		VkImageMemoryBarrier2 b {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
		b.srcStageMask = b.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
		b.srcAccessMask                 = VK_ACCESS_2_MEMORY_WRITE_BIT;
		b.dstAccessMask                 = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
		b.oldLayout                     = from;
		b.newLayout                     = to;
		b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		b.image                         = image;
		b.subresourceRange              = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, layers};
		VkDependencyInfo d {VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
		d.imageMemoryBarrierCount = 1;
		d.pImageMemoryBarriers    = &b;
		vkCmdPipelineBarrier2(cmd, &d);
	}
};

struct Image {
	VkImage        image  = VK_NULL_HANDLE;
	VkDeviceMemory memory = VK_NULL_HANDLE;
	VkImageView    view   = VK_NULL_HANDLE;
	uint32_t       width = 0, height = 0;
	VkFormat       format = VK_FORMAT_UNDEFINED;

	void Make(const Gpu& gpu, uint32_t w, uint32_t h, VkFormat f) {
		width = w, height = h, format = f;
		VkImageCreateInfo i {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
		i.imageType   = VK_IMAGE_TYPE_2D;
		i.format      = f;
		i.extent      = {w, h, 1};
		i.mipLevels = i.arrayLayers = 1;
		i.samples     = VK_SAMPLE_COUNT_1_BIT;
		i.usage       = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
		Vk(vkCreateImage(gpu.device, &i, nullptr, &image), "vkCreateImage");
		VkMemoryRequirements r;
		vkGetImageMemoryRequirements(gpu.device, image, &r);
		VkMemoryAllocateInfo a {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, r.size, gpu.Memory(r.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)};
		Vk(vkAllocateMemory(gpu.device, &a, nullptr, &memory), "vkAllocateMemory");
		Vk(vkBindImageMemory(gpu.device, image, memory, 0), "vkBindImageMemory");
		VkImageViewCreateInfo v {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
		v.image            = image;
		v.viewType         = VK_IMAGE_VIEW_TYPE_2D;
		v.format           = f;
		v.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
		Vk(vkCreateImageView(gpu.device, &v, nullptr, &view), "vkCreateImageView");
	}
	void Free(const Gpu& gpu) {
		vkDestroyImageView(gpu.device, view, nullptr);
		vkDestroyImage(gpu.device, image, nullptr);
		vkFreeMemory(gpu.device, memory, nullptr);
		*this = {};
	}
};

// Coded picture to RGB pixels.
struct Decoder {
	Gpu&             gpu;
	pyrowave_decoder pyro = nullptr;
	Image            plane[3], rgb;
	VkSampler             sampler  = VK_NULL_HANDLE;
	VkDescriptorSetLayout set_layout = VK_NULL_HANDLE;
	VkPipelineLayout      layout   = VK_NULL_HANDLE;
	VkPipeline            pipeline = VK_NULL_HANDLE;
	VkDescriptorPool      pool     = VK_NULL_HANDLE;
	VkDescriptorSet       set      = VK_NULL_HANDLE;

	explicit Decoder(Gpu& g): gpu(g) {
		VkSamplerCreateInfo s {VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
		s.magFilter = s.minFilter = VK_FILTER_LINEAR;
		s.addressModeU = s.addressModeV = s.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
		Vk(vkCreateSampler(gpu.device, &s, nullptr, &sampler), "vkCreateSampler");
		VkDescriptorSetLayoutBinding b[4] {};
		for (uint32_t i = 0; i < 4; i++) {
			b[i] = {i, i < 3 ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
		}
		VkDescriptorSetLayoutCreateInfo l {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, nullptr, 0, 4, b};
		Vk(vkCreateDescriptorSetLayout(gpu.device, &l, nullptr, &set_layout), "descriptor layout");
		VkPipelineLayoutCreateInfo p {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, nullptr, 0, 1, &set_layout};
		Vk(vkCreatePipelineLayout(gpu.device, &p, nullptr, &layout), "pipeline layout");
		VkShaderModuleCreateInfo m {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, nullptr, 0, sizeof(YUV_SPV), YUV_SPV};
		VkShaderModule           shader = VK_NULL_HANDLE;
		Vk(vkCreateShaderModule(gpu.device, &m, nullptr, &shader), "shader");
		VkComputePipelineCreateInfo c {VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
		c.stage  = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT, shader, "main"};
		c.layout = layout;
		Vk(vkCreateComputePipelines(gpu.device, VK_NULL_HANDLE, 1, &c, nullptr, &pipeline), "pipeline");
		vkDestroyShaderModule(gpu.device, shader, nullptr);
		const VkDescriptorPoolSize sizes[2] {{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 3}, {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1}};
		VkDescriptorPoolCreateInfo dp {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, nullptr, 0, 1, 2, sizes};
		Vk(vkCreateDescriptorPool(gpu.device, &dp, nullptr, &pool), "descriptor pool");
		VkDescriptorSetAllocateInfo da {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr, pool, 1, &set_layout};
		Vk(vkAllocateDescriptorSets(gpu.device, &da, &set), "descriptor set");
	}
	void Size(uint32_t w, uint32_t h) {
		if (rgb.width == w && rgb.height == h) { return; }
		vkQueueWaitIdle(gpu.queue);
		if (pyro != nullptr) {
			pyrowave_decoder_destroy(pyro);
			pyro = nullptr;
			for (auto& p: plane) { p.Free(gpu); }
			rgb.Free(gpu);
		}
		pyrowave_decoder_create_info d {gpu.pyro, static_cast<int>(w), static_cast<int>(h), PYROWAVE_CHROMA_SUBSAMPLING_420, false};
		if (pyrowave_decoder_create(&d, &pyro) != PYROWAVE_SUCCESS) { Die("PyroWave has no decoder for this size"); }
		plane[0].Make(gpu, w, h, VK_FORMAT_R8_UNORM);
		plane[1].Make(gpu, w / 2, h / 2, VK_FORMAT_R8_UNORM);
		plane[2].Make(gpu, w / 2, h / 2, VK_FORMAT_R8_UNORM);
		rgb.Make(gpu, w, h, VK_FORMAT_R8G8B8A8_UNORM);
		VkDescriptorImageInfo info[4];
		VkWriteDescriptorSet  write[4];
		for (uint32_t i = 0; i < 4; i++) {
			info[i]  = {i < 3 ? sampler : VK_NULL_HANDLE, i < 3 ? plane[i].view : rgb.view, VK_IMAGE_LAYOUT_GENERAL};
			write[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, i, 0, 1,
			            i < 3 ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &info[i], nullptr, nullptr};
		}
		vkUpdateDescriptorSets(gpu.device, 4, write, 0, nullptr);
	}
	static bool Refused(const char* what, int code) { // said at most 8 times
		static int told = 0;
		if (told++ < 8) { std::printf("a picture was refused: %s (%d)\n", what, code); }
		return false;
	}
	// Records into gpu.cmd; `rgb` ends in the general layout. False for bytes that are no whole picture.
	bool Record(const Received& in) {
		pyrowave_decoder_clear(pyro);
		if (const auto r = pyrowave_decoder_push_packet(pyro, in.bits.data(), in.bits.size()); r != PYROWAVE_SUCCESS) { return Refused("its bytes", r); }
		if (!pyrowave_decoder_decode_is_ready(pyro, false)) { return Refused("a part is missing", 0); }
		pyrowave_gpu_buffers to {};
		for (int i = 0; i < 3; i++) {
			gpu.Barrier(plane[i].image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL);
			to.planes[i] = {plane[i].image, plane[i].width, plane[i].height, plane[i].format, plane[i].format, 0, 0, VK_IMAGE_ASPECT_COLOR_BIT,
			                VK_COMPONENT_SWIZZLE_IDENTITY, VK_IMAGE_LAYOUT_GENERAL};
		}
		gpu.Barrier(rgb.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL);
		pyrowave_device_set_command_buffer(gpu.pyro, gpu.cmd);
		const auto r = pyrowave_decoder_decode_gpu_buffer(pyro, nullptr, nullptr, &to);
		pyrowave_device_set_command_buffer(gpu.pyro, VK_NULL_HANDLE);
		if (r != PYROWAVE_SUCCESS) { return Refused("decoding", r); }
		for (auto& p: plane) { gpu.Barrier(p.image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL); }
		vkCmdBindPipeline(gpu.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
		vkCmdBindDescriptorSets(gpu.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, 1, &set, 0, nullptr);
		vkCmdDispatch(gpu.cmd, (rgb.width + 7) / 8, (rgb.height + 7) / 8, 1);
		gpu.Barrier(rgb.image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL);
		return true;
	}
	void Dump(const char* path) const {
		const VkDeviceSize size = VkDeviceSize(rgb.width) * rgb.height * 4;
		VkBufferCreateInfo bi {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
		bi.size  = size;
		bi.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
		VkBuffer buffer;
		Vk(vkCreateBuffer(gpu.device, &bi, nullptr, &buffer), "vkCreateBuffer");
		VkMemoryRequirements r;
		vkGetBufferMemoryRequirements(gpu.device, buffer, &r);
		VkMemoryAllocateInfo a {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, r.size,
		                        gpu.Memory(r.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)};
		VkDeviceMemory memory;
		Vk(vkAllocateMemory(gpu.device, &a, nullptr, &memory), "vkAllocateMemory");
		Vk(vkBindBufferMemory(gpu.device, buffer, memory, 0), "vkBindBufferMemory");
		gpu.Begin();
		VkBufferImageCopy c {};
		c.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
		c.imageExtent      = {rgb.width, rgb.height, 1};
		vkCmdCopyImageToBuffer(gpu.cmd, rgb.image, VK_IMAGE_LAYOUT_GENERAL, buffer, 1, &c);
		gpu.Run();
		uint8_t* p = nullptr;
		Vk(vkMapMemory(gpu.device, memory, 0, size, 0, reinterpret_cast<void**>(&p)), "vkMapMemory");
		if (FILE* f = std::fopen(path, "wb")) {
			uint8_t h[54] = {'B', 'M'};
			const auto put = [&](int at, uint32_t v) { std::memcpy(h + at, &v, 4); };
			put(2, static_cast<uint32_t>(54 + size)), put(10, 54), put(14, 40), put(18, rgb.width), put(22, static_cast<uint32_t>(-static_cast<int32_t>(rgb.height))), put(26, 1u | 32u << 16u), put(34, static_cast<uint32_t>(size));
			for (VkDeviceSize i = 0; i < size; i += 4) { std::swap(p[i], p[i + 2]); }
			std::fwrite(h, 1, sizeof(h), f);
			std::fwrite(p, 1, size, f);
			std::fclose(f);
			std::printf("wrote %s\n", path);
		}
		vkDestroyBuffer(gpu.device, buffer, nullptr);
		vkFreeMemory(gpu.device, memory, nullptr);
	}
};

// ---- Figures, once a second

struct Figures {
	std::vector<float> decode, wire, encode, loop, age;
	uint32_t           shown = 0, pictures = 0, broken = 0;
	double             since = Now();
	std::vector<std::pair<uint64_t, double>> sent; // when each State went out

	static float Mid(std::vector<float>& v) {
		if (v.empty()) { return 0; }
		std::nth_element(v.begin(), v.begin() + static_cast<long>(v.size() / 2), v.end());
		return v[v.size() / 2];
	}
	void Sent(uint64_t sequence) {
		sent.emplace_back(sequence, Now());
		if (sent.size() > 512) { sent.erase(sent.begin(), sent.begin() + 256); }
	}
	void Got(const Received& in, float decode_ms) {
		pictures++;
		decode.push_back(decode_ms);
		wire.push_back(static_cast<float>(in.last - in.first));
		encode.push_back(in.info.encode_ms);
		age.push_back(static_cast<float>(Now() - in.last));
		for (const auto& [sequence, at]: sent) {
			if (sequence == in.info.state) { loop.push_back(static_cast<float>(Now() - at)); }
		}
	}
	void Say(Wire& wire_) {
		const double now = Now();
		if (now - since < 1000) { return; }
		uint32_t missed = 0;
		{ std::lock_guard lock(wire_.mutex); std::swap(missed, wire_.missed); }
		if (pictures != 0 || shown != 0) {
			std::printf("%5.1f pictures/s (%u skipped, %u broken), headset %5.1f/s | ms: encode %.1f, wire %.1f, waiting %.1f, decode %.1f, head to picture %.1f\n",
			            pictures * 1000 / (now - since), missed, broken, shown * 1000 / (now - since), Mid(encode), Mid(wire), Mid(age), Mid(decode), Mid(loop));
			std::fflush(stdout);
		}
		auto keep = std::move(sent);
		*this     = {};
		sent      = std::move(keep);
	}
};

// ---- OpenXR

// A flat picture hangs upright in the room, this far away and this wide, in front of where the player looked when it came.
constexpr float PLANE_DISTANCE_M = 2.5f;
constexpr float PLANE_WIDTH_M    = 3.2f;

struct Headset {
	XrInstance  instance = XR_NULL_HANDLE;
	XrSystemId  system   = XR_NULL_SYSTEM_ID;
	XrSession   session  = XR_NULL_HANDLE;
	XrSpace     view = XR_NULL_HANDLE, local = XR_NULL_HANDLE, stage = XR_NULL_HANDLE, gaze_space = XR_NULL_HANDLE;
	XrActionSet actions = XR_NULL_HANDLE;
	XrAction    gaze    = XR_NULL_HANDLE;
	struct Chain {
		XrSwapchain                            handle = XR_NULL_HANDLE;
		std::vector<XrSwapchainImageVulkanKHR> images;
		uint32_t                               width = 0, height = 0, layers = 0;
	};
	Chain       eyes_chain, flat_chain; // two layers, one for each eye; one layer, for both
	XrPosef     plane {{0, 0, 0, 1}, {0, 0, -PLANE_DISTANCE_M}}; // where a flat picture hangs, in local space
	bool        has_gaze = false, running = false, focused = false, over = false;
	std::string name;
	uint32_t    wanted_width = 0, wanted_height = 0;

	void Check(XrResult r, const char* what) const {
		if (XR_FAILED(r)) {
			char text[XR_MAX_RESULT_STRING_SIZE] = "?";
			if (instance != XR_NULL_HANDLE) { xrResultToString(instance, r, text); } else { std::snprintf(text, sizeof(text), "%d", r); }
			Die(std::string(what) + " failed: " + text);
		}
	}
	template <class F> F Function(const char* n) const {
		PFN_xrVoidFunction f = nullptr;
		Check(xrGetInstanceProcAddr(instance, n, &f), n);
		return reinterpret_cast<F>(f);
	}
	static std::vector<std::string> Words(const std::string& s) {
		std::vector<std::string> out(1);
		for (char c: s) { if (c == ' ') { out.emplace_back(); } else if (c != '\0') { out.back() += c; } }
		std::erase(out, "");
		return out;
	}
	void Start(Gpu& gpu) {
		uint32_t n = 0;
		Check(xrEnumerateInstanceExtensionProperties(nullptr, 0, &n, nullptr), "looking for an OpenXR runtime");
		std::vector<XrExtensionProperties> offered(n, {XR_TYPE_EXTENSION_PROPERTIES});
		xrEnumerateInstanceExtensionProperties(nullptr, n, &n, offered.data());
		has_gaze = std::any_of(offered.begin(), offered.end(), [](const auto& e) { return std::strcmp(e.extensionName, XR_EXT_EYE_GAZE_INTERACTION_EXTENSION_NAME) == 0; });
		const char*          use[] = {XR_KHR_VULKAN_ENABLE_EXTENSION_NAME, XR_EXT_EYE_GAZE_INTERACTION_EXTENSION_NAME};
		XrInstanceCreateInfo ii {XR_TYPE_INSTANCE_CREATE_INFO};
		std::strcpy(ii.applicationInfo.applicationName, "Kyty headset");
		ii.applicationInfo.apiVersion = XR_API_VERSION_1_0;
		ii.enabledExtensionCount      = has_gaze ? 2 : 1;
		ii.enabledExtensionNames      = use;
		Check(xrCreateInstance(&ii, &instance), "xrCreateInstance");
		XrSystemGetInfo si {XR_TYPE_SYSTEM_GET_INFO};
		si.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
		for (bool told = false;; told = true) {
			const auto r = xrGetSystem(instance, &si, &system);
			if (r != XR_ERROR_FORM_FACTOR_UNAVAILABLE) { Check(r, "looking for a headset"); break; }
			if (!told) { std::printf("waiting for a headset\n"); }
			if (!g_run) { std::exit(0); }
			std::this_thread::sleep_for(std::chrono::seconds(1));
		}
		XrSystemEyeGazeInteractionPropertiesEXT gp {XR_TYPE_SYSTEM_EYE_GAZE_INTERACTION_PROPERTIES_EXT};
		XrSystemProperties                      sp {XR_TYPE_SYSTEM_PROPERTIES, has_gaze ? &gp : nullptr};
		Check(xrGetSystemProperties(instance, system, &sp), "xrGetSystemProperties");
		has_gaze = has_gaze && gp.supportsEyeGazeInteraction == XR_TRUE;
		name     = sp.systemName;
		XrViewConfigurationView vc[2] {{XR_TYPE_VIEW_CONFIGURATION_VIEW}, {XR_TYPE_VIEW_CONFIGURATION_VIEW}};
		Check(xrEnumerateViewConfigurationViews(instance, system, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 2, &n, vc), "view sizes");
		wanted_width = vc[0].recommendedImageRectWidth, wanted_height = vc[0].recommendedImageRectHeight;
		std::printf("headset: %s, asks for %ux%u an eye, eye tracking: %s\n", name.c_str(), wanted_width, wanted_height, has_gaze ? "yes" : "no");

		XrGraphicsRequirementsVulkanKHR req {XR_TYPE_GRAPHICS_REQUIREMENTS_VULKAN_KHR};
		Check(Function<PFN_xrGetVulkanGraphicsRequirementsKHR>("xrGetVulkanGraphicsRequirementsKHR")(instance, system, &req), "graphics requirements");
		const auto names = [&](auto f) {
			uint32_t size = 0;
			Check(f(instance, system, 0, &size, nullptr), "Vulkan extensions");
			std::string s(size, '\0');
			Check(f(instance, system, size, &size, s.data()), "Vulkan extensions");
			return Words(s);
		};
		gpu.names[0] = names(Function<PFN_xrGetVulkanInstanceExtensionsKHR>("xrGetVulkanInstanceExtensionsKHR"));
		gpu.names[1] = names(Function<PFN_xrGetVulkanDeviceExtensionsKHR>("xrGetVulkanDeviceExtensionsKHR"));
		gpu.MakeInstance();
		Check(Function<PFN_xrGetVulkanGraphicsDeviceKHR>("xrGetVulkanGraphicsDeviceKHR")(instance, system, gpu.instance, &gpu.physical), "the headset's GPU");
		gpu.MakeDevice();
		XrGraphicsBindingVulkanKHR gb {XR_TYPE_GRAPHICS_BINDING_VULKAN_KHR, nullptr, gpu.instance, gpu.physical, gpu.device, gpu.family, 0};
		XrSessionCreateInfo        sc {XR_TYPE_SESSION_CREATE_INFO, &gb, 0, system};
		Check(xrCreateSession(instance, &sc, &session), "xrCreateSession");
		XrReferenceSpaceCreateInfo rs {XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
		rs.poseInReferenceSpace.orientation.w = 1;
		rs.referenceSpaceType                 = XR_REFERENCE_SPACE_TYPE_VIEW;
		Check(xrCreateReferenceSpace(session, &rs, &view), "view space");
		rs.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
		Check(xrCreateReferenceSpace(session, &rs, &local), "local space");
		rs.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_STAGE;
		if (XR_FAILED(xrCreateReferenceSpace(session, &rs, &stage))) { stage = XR_NULL_HANDLE; }
		if (has_gaze) { MakeGaze(); }
	}
	void MakeGaze() {
		XrActionSetCreateInfo as {XR_TYPE_ACTION_SET_CREATE_INFO};
		std::strcpy(as.actionSetName, "eyes");
		std::strcpy(as.localizedActionSetName, "Eyes");
		Check(xrCreateActionSet(instance, &as, &actions), "xrCreateActionSet");
		XrActionCreateInfo ac {XR_TYPE_ACTION_CREATE_INFO};
		ac.actionType = XR_ACTION_TYPE_POSE_INPUT;
		std::strcpy(ac.actionName, "gaze");
		std::strcpy(ac.localizedActionName, "Gaze");
		Check(xrCreateAction(actions, &ac, &gaze), "xrCreateAction");
		XrActionSuggestedBinding b {gaze, XR_NULL_PATH};
		xrStringToPath(instance, "/user/eyes_ext/input/gaze_ext/pose", &b.binding);
		XrInteractionProfileSuggestedBinding sb {XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING};
		xrStringToPath(instance, "/interaction_profiles/ext/eye_gaze_interaction", &sb.interactionProfile);
		sb.countSuggestedBindings = 1;
		sb.suggestedBindings      = &b;
		Check(xrSuggestInteractionProfileBindings(instance, &sb), "gaze binding");
		XrActionSpaceCreateInfo sp {XR_TYPE_ACTION_SPACE_CREATE_INFO};
		sp.action                          = gaze;
		sp.poseInActionSpace.orientation.w = 1;
		Check(xrCreateActionSpace(session, &sp, &gaze_space), "gaze space");
		XrSessionActionSetsAttachInfo at {XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO, nullptr, 1, &actions};
		Check(xrAttachSessionActionSets(session, &at), "attaching actions");
	}
	void MakeSwapchain(Chain& chain, uint32_t w, uint32_t h, uint32_t layers) const {
		if (chain.width == w && chain.height == h) { return; }
		if (chain.handle != XR_NULL_HANDLE) { xrDestroySwapchain(chain.handle); }
		uint32_t n = 0;
		xrEnumerateSwapchainFormats(session, 0, &n, nullptr);
		std::vector<int64_t> formats(n);
		xrEnumerateSwapchainFormats(session, n, &n, formats.data());
		// The pixels are display-encoded already: they are copied as they are into an sRGB image.
		if (std::find(formats.begin(), formats.end(), int64_t(VK_FORMAT_R8G8B8A8_SRGB)) == formats.end()) { Die("the runtime has no R8G8B8A8_SRGB images"); }
		XrSwapchainCreateInfo ci {XR_TYPE_SWAPCHAIN_CREATE_INFO};
		ci.usageFlags  = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT;
		ci.format      = VK_FORMAT_R8G8B8A8_SRGB;
		ci.sampleCount = ci.faceCount = ci.mipCount = 1;
		ci.width = chain.width = w;
		ci.height = chain.height = h;
		ci.arraySize = chain.layers = layers;
		Check(xrCreateSwapchain(session, &ci, &chain.handle), "xrCreateSwapchain");
		xrEnumerateSwapchainImages(chain.handle, 0, &n, nullptr);
		chain.images.assign(n, {XR_TYPE_SWAPCHAIN_IMAGE_VULKAN_KHR});
		Check(xrEnumerateSwapchainImages(chain.handle, n, &n, reinterpret_cast<XrSwapchainImageBaseHeader*>(chain.images.data())), "swapchain images");
	}
	void Events() {
		for (XrEventDataBuffer e {XR_TYPE_EVENT_DATA_BUFFER}; xrPollEvent(instance, &e) == XR_SUCCESS; e = {XR_TYPE_EVENT_DATA_BUFFER}) {
			if (e.type == XR_TYPE_EVENT_DATA_INSTANCE_LOSS_PENDING) { over = true; }
			if (e.type != XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED) { continue; }
			const auto state = reinterpret_cast<const XrEventDataSessionStateChanged&>(e).state;
			focused          = state == XR_SESSION_STATE_FOCUSED;
			if (state == XR_SESSION_STATE_READY) {
				XrSessionBeginInfo b {XR_TYPE_SESSION_BEGIN_INFO, nullptr, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO};
				Check(xrBeginSession(session, &b), "xrBeginSession");
				running = true;
			} else if (state == XR_SESSION_STATE_STOPPING) {
				xrEndSession(session);
				running = false;
			} else if (state == XR_SESSION_STATE_EXITING || state == XR_SESSION_STATE_LOSS_PENDING) {
				over = true;
			}
		}
	}
	static bool Locate(XrSpace what, XrSpace base, XrTime time, XrSpaceLocationFlags need, XrPosef& out) {
		XrSpaceLocation l {XR_TYPE_SPACE_LOCATION};
		if (what == XR_NULL_HANDLE || base == XR_NULL_HANDLE || XR_FAILED(xrLocateSpace(what, base, time, &l)) || (l.locationFlags & need) != need) { return false; }
		out = l.pose;
		return true;
	}
	bool Eyes(XrTime time, XrView (&eyes)[2]) const {
		XrViewLocateInfo li {XR_TYPE_VIEW_LOCATE_INFO, nullptr, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, time, view};
		XrViewState      vs {XR_TYPE_VIEW_STATE};
		uint32_t         n = 0;
		eyes[0] = eyes[1] = {XR_TYPE_VIEW};
		return XR_SUCCEEDED(xrLocateViews(session, &li, &vs, 2, &n, eyes)) && (vs.viewStateFlags & XR_VIEW_STATE_POSITION_VALID_BIT) != 0;
	}
	void Read(XrTime time, Link::State& s) const {
		XrPosef p;
		if (Locate(view, local, time, XR_SPACE_LOCATION_ORIENTATION_VALID_BIT, p)) { s.head = FromXr(p); }
		if (Locate(local, stage, time, XR_SPACE_LOCATION_ORIENTATION_VALID_BIT | XR_SPACE_LOCATION_POSITION_VALID_BIT, p)) { s.origin_in_stage = FromXr(p); }
		if (gaze_space != XR_NULL_HANDLE && focused) {
			XrActiveActionSet active {actions, XR_NULL_PATH};
			XrActionsSyncInfo sync {XR_TYPE_ACTIONS_SYNC_INFO, nullptr, 1, &active};
			xrSyncActions(session, &sync);
			if (Locate(gaze_space, view, time, XR_SPACE_LOCATION_ORIENTATION_VALID_BIT | XR_SPACE_LOCATION_ORIENTATION_TRACKED_BIT, p)) {
				const auto d = Turn(p.orientation, {0, 0, -1});
				s.gaze_valid = 1;
				s.gaze[0] = d.x, s.gaze[1] = d.y, s.gaze[2] = d.z;
			}
		}
		XrView eyes[2];
		if (Eyes(time, eyes)) { // one field of view for both eyes: the larger on every side
			const auto &l = eyes[0].fov, &r = eyes[1].fov;
			const auto &a = eyes[0].pose.position, &b = eyes[1].pose.position;
			s.optics = {std::max(std::tan(-l.angleLeft), std::tan(r.angleRight)), std::max(std::tan(l.angleRight), std::tan(-r.angleLeft)),
			            std::max(std::tan(l.angleUp), std::tan(r.angleUp)), std::max(std::tan(-l.angleDown), std::tan(-r.angleDown)),
			            std::sqrt((a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y) + (a.z - b.z) * (a.z - b.z)) / 2};
		}
	}
	// The decoder's picture into the next image of the swapchain. Records into gpu.cmd and runs it.
	void Show(const Gpu& gpu, const Decoder& from, const Chain& chain) const {
		uint32_t i = 0;
		XrSwapchainImageAcquireInfo ai {XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
		XrSwapchainImageWaitInfo    wi {XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO, nullptr, XR_INFINITE_DURATION};
		XrSwapchainImageReleaseInfo ri {XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
		Check(xrAcquireSwapchainImage(chain.handle, &ai, &i), "acquiring an image");
		Check(xrWaitSwapchainImage(chain.handle, &wi), "waiting for an image");
		VkImageCopy c[2] {};
		const auto [width, height, layers] = std::tuple(chain.width, chain.height, chain.layers);
		const VkImage to = chain.images[i].image;
		for (uint32_t eye = 0; eye < layers; eye++) {
			c[eye] = {{VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {static_cast<int32_t>(eye * width), 0, 0}, {VK_IMAGE_ASPECT_COLOR_BIT, 0, eye, 1}, {0, 0, 0}, {width, height, 1}};
		}
		gpu.Barrier(to, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, layers);
		vkCmdCopyImage(gpu.cmd, from.rgb.image, VK_IMAGE_LAYOUT_GENERAL, to, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, layers, c);
		gpu.Barrier(to, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, layers);
		gpu.Run();
		Check(xrReleaseSwapchainImage(chain.handle, &ri), "releasing an image");
	}
	// The views of a picture, at the pose and with the field of view it was drawn for.
	XrSpace Place(XrTime time, const Link::Picture& p, XrCompositionLayerProjectionView (&views)[2]) const {
		XrView     eyes[2];
		const bool known = Eyes(time, eyes);
		const auto& o    = p.optics;
		for (int eye = 0; eye < 2; eye++) {
			auto& v = views[eye];
			v       = {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW};
			v.pose  = known ? eyes[eye].pose : XrPosef {{0, 0, 0, 1}, {eye == 0 ? -o.eye_offset_m : o.eye_offset_m, 0, 0}};
			if (p.head.valid != 0) { v.pose = Compose(ToXr(p.head), v.pose); }
			v.fov      = {std::atan(eye == 0 ? -o.out : -o.in), std::atan(eye == 0 ? o.in : o.out), std::atan(o.top), std::atan(-o.bottom)};
			v.subImage = {eyes_chain.handle, {{0, 0}, {static_cast<int32_t>(eyes_chain.width), static_cast<int32_t>(eyes_chain.height)}}, static_cast<uint32_t>(eye)};
		}
		return p.head.valid != 0 ? local : view;
	}
	// Hangs the plane for flat pictures upright in front of the head, at its height.
	void HangPlane(XrTime time) {
		XrPosef head;
		if (!Locate(view, local, time, XR_SPACE_LOCATION_ORIENTATION_VALID_BIT, head)) { return; }
		const auto  ahead  = Turn(head.orientation, {0, 0, -1});
		const float length = std::hypot(ahead.x, ahead.z);
		if (length < 0.2f) { return; } // looking straight up or down: it stays where it was
		const float turn = std::atan2(-ahead.x, -ahead.z);
		plane            = {{0, std::sin(turn / 2), 0, std::cos(turn / 2)},
		                    {head.position.x + ahead.x / length * PLANE_DISTANCE_M, head.position.y, head.position.z + ahead.z / length * PLANE_DISTANCE_M}};
	}
};

} // namespace

int main(int argc, char** argv) {
	Wire        wire;
	bool        no_headset = false;
	uint32_t    eye_max    = 1728;
	double      bits = 1.5, seconds = 0;
	std::string dump;
	for (int i = 1; i < argc; i++) {
		const std::string a = argv[i];
		const char*       v = i + 1 < argc ? argv[i + 1] : "";
		if (a == "--no-headset") { no_headset = true; continue; }
		i++;
		if (a == "--connect" && std::strchr(v, ':') != nullptr) { wire.host.assign(v, std::strchr(v, ':')); wire.port = std::strchr(v, ':') + 1; }
		else if (a == "--eye") { eye_max = static_cast<uint32_t>(std::atoi(v)); }
		else if (a == "--bits") { bits = std::atof(v); }
		else if (a == "--dump") { dump = v; }
		else if (a == "--seconds") { seconds = std::atof(v); }
		else { Die("unknown option " + a + " (see the head of main.cpp)"); }
	}
	if (eye_max < 256 || eye_max > Link::MAX_EYE_SIZE || bits < 0.1 || bits > 8) { Die("--eye takes 256 to 4096, --bits 0.1 to 8"); }
	std::signal(SIGINT, [](int) { g_run = false; });
#ifdef _WIN32
	WSADATA wsa;
	WSAStartup(MAKEWORD(2, 2), &wsa);
	timeBeginPeriod(1);
	SetPriorityClass(GetCurrentProcess(), HIGH_PRIORITY_CLASS);
#else
	std::signal(SIGPIPE, SIG_IGN);
#endif
	Gpu     gpu;
	Headset headset;
	uint32_t w = eye_max, h = eye_max;
	if (no_headset) {
		gpu.MakeInstance();
		gpu.PickGpu();
		gpu.MakeDevice();
	} else {
		headset.Start(gpu);
		const double scale = std::min(1.0, double(eye_max) / std::max(headset.wanted_width, headset.wanted_height));
		w = static_cast<uint32_t>(headset.wanted_width * scale), h = static_cast<uint32_t>(headset.wanted_height * scale);
	}
	w &= ~15u, h &= ~15u;
	wire.hello.eye_width = w, wire.hello.eye_height = h;
	wire.hello.picture_bytes = static_cast<uint32_t>(2.0 * w * h * bits / 8) & ~3u;
	std::snprintf(wire.hello.name, sizeof(wire.hello.name), "%s", no_headset ? "test" : headset.name.c_str());
	std::printf("asking for %ux%u an eye, %u bytes a picture (%.0f Mbit/s at 60)\n", w, h, wire.hello.picture_bytes, wire.hello.picture_bytes * 8 * 60 / 1e6);
	Decoder decoder(gpu);
	wire.thread = std::thread([&] { wire.Main(); });

	Figures       figures;
	Received      in;
	Link::Picture shown;
	bool          have     = false;
	uint64_t      sequence = 0;
	const double  start    = Now();
	auto          next     = Clock::now();
	// Decodes the newest picture, if there is one; `have` tells whether there is one to show.
	const auto take = [&](auto show) {
		if (!wire.Take(in)) { return; }
		if (in.bits.empty()) { have = false; return; }
		const auto& p = in.info;
		if (p.width == 0 || p.width > 2 * Link::MAX_EYE_SIZE || p.height == 0 || p.height > Link::MAX_EYE_SIZE || p.width % 4 != 0 || p.height % 2 != 0 ||
		    p.flat_width > p.width || p.flat_height > p.height || (p.flat_width == 0) != (p.flat_height == 0)) { figures.broken++; return; }
		const double t = Now();
		decoder.Size(p.width, p.height);
		gpu.Begin();
		if (!decoder.Record(in)) { Vk(vkEndCommandBuffer(gpu.cmd), "vkEndCommandBuffer"); figures.broken++; return; }
		show();
		figures.Got(in, static_cast<float>(Now() - t));
		if (!have || (p.flat_width != 0) != (shown.flat_width != 0)) {
			std::printf("%s\n", p.flat_width != 0 ? ("flat picture, " + std::to_string(p.flat_width) + "x" + std::to_string(p.flat_height) + ": on a plane in the room").c_str() : "both eyes: 3D");
		}
		shown = p;
		have  = true;
	};
	while (g_run && !headset.over && (seconds == 0 || Now() - start < seconds * 1000)) {
		Link::State state;
		state.sequence = ++sequence;
		if (no_headset) {
			next += std::chrono::microseconds(8333);
			std::this_thread::sleep_until(next);
			const float half = 0.25f * static_cast<float>(std::sin((Now() - start) / 1000.0)); // turns 29 degrees to each side
			state.head       = {1, {0, std::sin(half), 0, std::cos(half)}, {0, 0, 0}};
			state.optics     = {1.376f, 0.839f, 1.0f, 1.0f, 0.032f};
			state.gaze_valid = 1;
			if (wire.Send(Link::Kind::State, &state, sizeof(state))) { figures.Sent(sequence); }
			take([&] { gpu.Run(); });
			figures.shown++;
			figures.Say(wire);
			continue;
		}
		headset.Events();
		if (!headset.running) { std::this_thread::sleep_for(std::chrono::milliseconds(20)); continue; }
		XrFrameState     frame {XR_TYPE_FRAME_STATE};
		XrFrameWaitInfo  fw {XR_TYPE_FRAME_WAIT_INFO};
		XrFrameBeginInfo fb {XR_TYPE_FRAME_BEGIN_INFO};
		headset.Check(xrWaitFrame(headset.session, &fw, &frame), "xrWaitFrame");
		headset.Read(frame.predictedDisplayTime, state);
		if (wire.Send(Link::Kind::State, &state, sizeof(state))) { figures.Sent(sequence); }
		headset.Check(xrBeginFrame(headset.session, &fb), "xrBeginFrame");
		take([&] {
			const auto& p    = in.info;
			const bool  flat = p.flat_width != 0;
			auto&       to   = flat ? headset.flat_chain : headset.eyes_chain;
			headset.MakeSwapchain(to, flat ? p.flat_width : p.width / 2, flat ? p.flat_height : p.height, flat ? 1 : 2);
			headset.Show(gpu, decoder, to);
			if (flat && (!have || shown.flat_width == 0)) { headset.HangPlane(frame.predictedDisplayTime); }
		});
		XrCompositionLayerProjection       layer {XR_TYPE_COMPOSITION_LAYER_PROJECTION};
		XrCompositionLayerProjectionView   views[2];
		XrCompositionLayerQuad             quad {XR_TYPE_COMPOSITION_LAYER_QUAD};
		const XrCompositionLayerBaseHeader* layers[1];
		XrFrameEndInfo                     fe {XR_TYPE_FRAME_END_INFO, nullptr, frame.predictedDisplayTime, XR_ENVIRONMENT_BLEND_MODE_OPAQUE};
		if (have && frame.shouldRender == XR_TRUE) {
			if (shown.flat_width != 0) {
				const auto& chain  = headset.flat_chain;
				quad.space         = headset.local;
				quad.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
				quad.subImage      = {chain.handle, {{0, 0}, {static_cast<int32_t>(chain.width), static_cast<int32_t>(chain.height)}}, 0};
				quad.pose          = headset.plane;
				quad.size          = {PLANE_WIDTH_M, PLANE_WIDTH_M * static_cast<float>(chain.height) / static_cast<float>(chain.width)};
				layers[0]          = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&quad);
			} else {
				layer.space     = headset.Place(frame.predictedDisplayTime, shown, views);
				layer.viewCount = 2;
				layer.views     = views;
				layers[0]       = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&layer);
			}
			fe.layerCount   = 1;
			fe.layers       = layers;
			figures.shown++;
		}
		headset.Check(xrEndFrame(headset.session, &fe), "xrEndFrame");
		figures.Say(wire);
	}
	if (!dump.empty() && have) { decoder.Dump(dump.c_str()); }
	g_run = false;
	wire.Stop();
	vkDeviceWaitIdle(gpu.device);
	if (headset.instance != XR_NULL_HANDLE) { xrDestroyInstance(headset.instance); }
	std::fflush(stdout);
	std::_Exit(0); // the driver frees the rest
}
