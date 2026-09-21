#include "tfpch.h"

#include "VulkanContext.h"
#include "GPUMemoryTracker.h"

#include <vulkan/vulkan.hpp>

#include <GLFW/glfw3.h>

VULKAN_HPP_DEFAULT_DISPATCH_LOADER_DYNAMIC_STORAGE

namespace Timefall
{
	static std::expected<PFN_vkGetInstanceProcAddr, std::string> LoadVulkanLibrary()
	{
		HMODULE vulkanLibrary = LoadLibraryA("vulkan-1.dll");
		if (!vulkanLibrary)
			return std::unexpected("vulkan-1.dll not found - no Vulkan driver installed?");

		auto gipa = reinterpret_cast<PFN_vkGetInstanceProcAddr>(GetProcAddress(vulkanLibrary, "vkGetInstanceProcAddr"));
		if (!gipa)
			return std::unexpected("vkGetInstanceProcAddr missing from vulkan-1.dll");

		return gipa;
	}

	constexpr std::string_view s_SuppressedMessageIds[]{
		"BestPractices-PushConstants",
	};

	VKAPI_ATTR VkBool32 VKAPI_CALL DebugCallback(vk::DebugUtilsMessageSeverityFlagBitsEXT severity, vk::DebugUtilsMessageTypeFlagsEXT type,
		const vk::DebugUtilsMessengerCallbackDataEXT* data, void*)
	{
		using Severity = vk::DebugUtilsMessageSeverityFlagBitsEXT;
		using Type = vk::DebugUtilsMessageTypeFlagBitsEXT;

		const char* tag = (type & Type::ePerformance) ? "[Vulkan][Perf]" : "[Vulkan]";

		// The message id names the check: a VUID- prefix is a spec violation, anything else is the
		// layer's own advice. Without it a warning and an error read the same in the log.
		const char* id = data->pMessageIdName ? data->pMessageIdName : "<no-id>";

		if (std::ranges::contains(s_SuppressedMessageIds, std::string_view(id)))
			return vk::False;

		if (severity & Severity::eError)
			TF_CORE_ERROR("{0}[{1}] {2}", tag, id, data->pMessage);
		else if (severity & Severity::eWarning)
			TF_CORE_WARN("{0}[{1}] {2}", tag, id, data->pMessage);
		else
			TF_CORE_INFO("{0}[{1}] {2}", tag, id, data->pMessage);

		return vk::False;
	}

	VulkanContext& VulkanContext::Get()
	{
		static VulkanContext s_Instance;
		return s_Instance;
	}

	std::expected<void, std::string> Timefall::VulkanContext::Init(bool enableDebug)
	{
		m_DebugEnabled = enableDebug;

		auto gipa = LoadVulkanLibrary();
		if (!gipa)
			return std::unexpected(gipa.error());

		VULKAN_HPP_DEFAULT_DISPATCHER.init(*gipa);

		if (auto result = CreateInstance(); !result)
			return result;

		if (m_DebugEnabled)
		{
			if (auto result = CreateDebugMessenger(); !result)
				return result;
		}

		if (auto result = SelectPhysicalDevice(); !result)
			return result;

		if (auto result = CreateDevice(); !result)
			return result;

		if (auto result = CreateAllocator(); !result)
			return result;

		QueryLimits();
		return {};
	}

	std::expected<void, std::string> VulkanContext::CreateInstance()
	{
		const vk::ApplicationInfo app{.pApplicationName = "Timefall",
			.applicationVersion = 1,
			.pEngineName = "Timefall",
			.engineVersion = 1,
			.apiVersion = vk::ApiVersion14};

		std::vector<const char*> layers;
		std::vector<const char*> extensions;

		// VK_KHR_surface + the platform surface extension; required by the device's VK_KHR_swapchain.
		uint32_t glfwExtensionCount = 0;
		const char** glfwExtensions = glfwGetRequiredInstanceExtensions(&glfwExtensionCount);
		if (!glfwExtensions)
			return std::unexpected("glfwGetRequiredInstanceExtensions failed - no Vulkan-capable window system");

		extensions.assign(glfwExtensions, glfwExtensions + glfwExtensionCount);

		// Required by getSurfaceCapabilities2KHR / getSurfaceFormats2KHR; GLFW never adds it.
		extensions.push_back(vk::KHRGetSurfaceCapabilities2ExtensionName);

		if (m_DebugEnabled)
		{
			layers.push_back("VK_LAYER_KHRONOS_validation");
			extensions.push_back(vk::EXTDebugUtilsExtensionName);
		}

		const vk::ValidationFeatureEnableEXT enabled[]{
			vk::ValidationFeatureEnableEXT::eSynchronizationValidation, vk::ValidationFeatureEnableEXT::eBestPractices};

		const vk::ValidationFeaturesEXT validation{
			.enabledValidationFeatureCount = (uint32_t)std::size(enabled), .pEnabledValidationFeatures = enabled};

		auto instance = vk::createInstance({.pNext = m_DebugEnabled ? &validation : nullptr,
			.pApplicationInfo = &app,
			.enabledLayerCount = (uint32_t)layers.size(),
			.ppEnabledLayerNames = layers.data(),
			.enabledExtensionCount = (uint32_t)extensions.size(),
			.ppEnabledExtensionNames = extensions.data()});

		if (!instance)
			return std::unexpected(std::format("vkCreateInstance failed {0}", vk::to_string(instance.error())));

		m_Instance = *instance;
		VULKAN_HPP_DEFAULT_DISPATCHER.init(m_Instance);

		TF_CORE_INFO("Vulkan instance created (1.4)");
		return {};
	}

	std::expected<void, std::string> VulkanContext::CreateDebugMessenger()
	{
		using Sev = vk::DebugUtilsMessageSeverityFlagBitsEXT;
		using Type = vk::DebugUtilsMessageTypeFlagBitsEXT;

		auto messenger = m_Instance.createDebugUtilsMessengerEXT({
			.messageSeverity = Sev::eError | Sev::eWarning,
			.messageType = Type::eGeneral | Type::eValidation | Type::ePerformance,
			.pfnUserCallback = DebugCallback,
		});

		if (!messenger)
			return std::unexpected(std::format("Debug messenger failed: {0}", vk::to_string(messenger.error())));

		m_Messenger = *messenger;
		return {};
	}

	float VulkanContext::ClampLineWidth(float width) const
	{
		float clamped = std::clamp(width, m_LineWidthRange[0], m_LineWidthRange[1]);

		if (m_LineWidthGranularity > 0.0f)
			clamped = m_LineWidthRange[0] + std::round((clamped - m_LineWidthRange[0]) / m_LineWidthGranularity) * m_LineWidthGranularity;

		return std::clamp(clamped, m_LineWidthRange[0], m_LineWidthRange[1]);
	}

	bool VulkanContext::IsDeviceLocalMemoryType(uint32_t memoryTypeIndex) const
	{
		VkMemoryPropertyFlags flags = 0;
		vmaGetMemoryTypeProperties(m_Allocator, memoryTypeIndex, &flags);
		return (flags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) != 0;
	}

	void VulkanContext::SetObjectName(uint64_t handle, vk::ObjectType type, const char* name) const
	{
		if (!m_DebugEnabled || !m_Device)
			return;

		(void)m_Device.setDebugUtilsObjectNameEXT({.objectType = type, .objectHandle = handle, .pObjectName = name});
	}

	std::expected<void, std::string> VulkanContext::SelectPhysicalDevice()
	{
		auto devices = m_Instance.enumeratePhysicalDevices();
		if (!devices || devices->empty())
			return std::unexpected("No Vulkan physical devices found");

		for (const auto& candidate : *devices)
		{
			const auto& chain = candidate.getProperties2<vk::PhysicalDeviceProperties2, vk::PhysicalDeviceDriverProperties>();

			const auto& props = chain.get<vk::PhysicalDeviceProperties2>().properties;
			const auto& driver = chain.get<vk::PhysicalDeviceDriverProperties>();

			if (props.apiVersion < vk::ApiVersion14)
				continue;
			if (props.deviceType != vk::PhysicalDeviceType::eDiscreteGpu)
				continue;

			const auto& families = candidate.getQueueFamilyProperties2();
			for (uint32_t i = 0; i < families.size(); i++)
			{
				if (!(families[i].queueFamilyProperties.queueFlags & vk::QueueFlagBits::eGraphics))
					continue;

				m_PhysicalDevice = candidate;
				m_GraphicsQueueFamily = i;

				TF_CORE_INFO("Physical device: {0} ({1})", std::string_view(props.deviceName), std::string_view(driver.driverInfo));
				return {};
			}
		}

		return std::unexpected("No discrete GPU reporting Vulkan 1.4 with a graphics queue");
	}

	std::expected<void, std::string> VulkanContext::CreateDevice()
	{
		auto available = m_PhysicalDevice.enumerateDeviceExtensionProperties();
		if (available)
		{
			auto has = [&](std::string_view name) {
				return std::ranges::any_of(*available, [name](const auto& e) { return std::string_view(e.extensionName) == name; });
			};
			m_Robustness2Avaiable = has(vk::EXTRobustness2ExtensionName);
			m_MemoryBudgetAvailable = has(vk::EXTMemoryBudgetExtensionName);
		}

		const auto& supported = m_PhysicalDevice.getFeatures2<vk::PhysicalDeviceFeatures2, vk::PhysicalDeviceVulkan11Features,
			vk::PhysicalDeviceVulkan12Features, vk::PhysicalDeviceVulkan13Features, vk::PhysicalDeviceVulkan14Features>();

		const auto& sBase = supported.get<vk::PhysicalDeviceFeatures2>().features;
		const auto& s11 = supported.get<vk::PhysicalDeviceVulkan11Features>();
		const auto& s12 = supported.get<vk::PhysicalDeviceVulkan12Features>();
		const auto& s13 = supported.get<vk::PhysicalDeviceVulkan13Features>();
		const auto& s14 = supported.get<vk::PhysicalDeviceVulkan14Features>();

		const std::pair<vk::Bool32, const char*> required[]{{s11.shaderDrawParameters, "shaderDrawParameters"},
			{s12.timelineSemaphore, "timelineSemaphore"}, {s14.hostImageCopy, "hostImageCopy"}, {s14.maintenance5, "maintenance5"},
			{s14.maintenance6, "maintenance6"}, {s13.maintenance4, "maintenance4"}, {s13.dynamicRendering, "dynamicRendering"},
			{s13.synchronization2, "synchronization2"}, {s13.shaderDemoteToHelperInvocation, "shaderDemoteToHelperInvocation"},
			{s12.descriptorIndexing, "descriptorIndexing"}, {s12.runtimeDescriptorArray, "runtimeDescriptorArray"},
			{s12.descriptorBindingPartiallyBound, "descriptorBindingPartiallyBound"},
			{s12.descriptorBindingVariableDescriptorCount, "descriptorBindingVariableDescriptorCount"},
			{s12.descriptorBindingSampledImageUpdateAfterBind, "descriptorBindingSampledImageUpdateAfterBind"},
			{s12.shaderSampledImageArrayNonUniformIndexing, "shaderSampledImageArrayNonUniformIndexing"},
			{s12.bufferDeviceAddress, "bufferDeviceAddress"}, {sBase.samplerAnisotropy, "samplerAnisotropy"},
			{sBase.independentBlend, "independentBlend"}, {sBase.imageCubeArray, "imageCubeArray"}};

		for (const auto& [ok, name] : required)
			if (!ok)
				return std::unexpected(std::format("Device lacks required feature {0}", name));

		m_WideLinesAvailable = sBase.wideLines == vk::True;
		m_SmoothLinesAvailable = s14.smoothLines == vk::True;

		vk::PhysicalDeviceVulkan14Features f14{};
		f14.hostImageCopy = vk::True; // vkCopyMemoryToImage - no staging buffer for textures
		f14.maintenance5 = vk::True; // bindIndexBuffer2, BufferUsageFlags2
		f14.maintenance6 = vk::True; // bindDescriptorSets2, pushConstants2, pushDescriptorSet2
		f14.smoothLines = m_SmoothLinesAvailable ? vk::True : vk::False;

		vk::PhysicalDeviceVulkan13Features f13{.pNext = &f14};
		f13.dynamicRendering = vk::True;
		f13.synchronization2 = vk::True;
		f13.maintenance4 = vk::True; // a draw may push a subrange of the layout's shared 128-byte range
		f13.shaderDemoteToHelperInvocation = vk::True; // Slang lowers `discard` to OpDemoteToHelperInvocation

		vk::PhysicalDeviceVulkan12Features f12{.pNext = &f13};
		f12.timelineSemaphore = vk::True; // the frame clock; there are no fences
		f12.descriptorIndexing = vk::True;
		f12.runtimeDescriptorArray = vk::True;
		f12.descriptorBindingPartiallyBound = vk::True;
		f12.descriptorBindingVariableDescriptorCount = vk::True;
		f12.descriptorBindingSampledImageUpdateAfterBind = vk::True;
		f12.shaderSampledImageArrayNonUniformIndexing = vk::True;
		f12.bufferDeviceAddress = vk::True;

		vk::PhysicalDeviceVulkan11Features f11{.pNext = &f12};
		f11.shaderDrawParameters = vk::True; // gl_BaseVertex: Slang zero-bases SV_VertexID with it
		f11.multiview = vk::True;

		vk::PhysicalDeviceFeatures2 features2{.pNext = &f11};
		features2.features.samplerAnisotropy = vk::True;
		features2.features.independentBlend = vk::True; // entity-ID attachment disables blending while color keeps it
		features2.features.imageCubeArray = vk::True; // VK_IMAGE_VIEW_TYPE_CUBE_ARRAY views for the bindless cube-array table
		features2.features.wideLines = m_WideLinesAvailable ? vk::True : vk::False;

		constexpr float priority = 1.0f;
		const vk::DeviceQueueCreateInfo queue{.queueFamilyIndex = m_GraphicsQueueFamily, .queueCount = 1, .pQueuePriorities = &priority};

		std::vector<const char*> deviceExtensions{vk::KHRSwapchainExtensionName};
		if (m_MemoryBudgetAvailable)
			deviceExtensions.push_back(vk::EXTMemoryBudgetExtensionName);

		auto device = m_PhysicalDevice.createDevice({.pNext = &features2,
			.queueCreateInfoCount = 1,
			.pQueueCreateInfos = &queue,
			.enabledExtensionCount = (uint32_t)deviceExtensions.size(),
			.ppEnabledExtensionNames = deviceExtensions.data(),
			.pEnabledFeatures = nullptr});

		if (!device)
			return std::unexpected(std::format("vkCreateDevice failed {}", vk::to_string(device.error())));

		m_Device = *device;
		VULKAN_HPP_DEFAULT_DISPATCHER.init(m_Device);

		const auto deviceLimits = m_PhysicalDevice.getProperties().limits;
		m_LineWidthRange[0] = m_WideLinesAvailable ? deviceLimits.lineWidthRange[0] : 1.0f;
		m_LineWidthRange[1] = m_WideLinesAvailable ? deviceLimits.lineWidthRange[1] : 1.0f;
		m_LineWidthGranularity = deviceLimits.lineWidthGranularity;

		TF_CORE_INFO("Line rasterization: wideLines {0} (range {1}-{2}), smoothLines {3}",
			m_WideLinesAvailable ? "supported" : "unavailable", m_LineWidthRange[0], m_LineWidthRange[1],
			m_SmoothLinesAvailable ? "supported" : "unavailable");

		m_GraphicsQueue = m_Device.getQueue2({.queueFamilyIndex = m_GraphicsQueueFamily, .queueIndex = 0});

		if (!m_GraphicsQueue)
			return std::unexpected("vkGetDeviceQueue2 returned a null queue - DeviceQueueInfo2::flags mismatch");

		SetObjectName(m_Instance, "Instance");
		SetObjectName(m_PhysicalDevice, "PhysicalDevice");
		SetObjectName(m_Device, "Device");
		SetObjectName(m_GraphicsQueue, "GraphicsQueue");
		return {};
	}

	std::expected<void, std::string> VulkanContext::CreateAllocator()
	{
		VmaVulkanFunctions fns{};
		fns.vkGetInstanceProcAddr = VULKAN_HPP_DEFAULT_DISPATCHER.vkGetInstanceProcAddr;
		fns.vkGetDeviceProcAddr = VULKAN_HPP_DEFAULT_DISPATCHER.vkGetDeviceProcAddr;
		fns.vkGetPhysicalDeviceMemoryProperties2KHR = VULKAN_HPP_DEFAULT_DISPATCHER.vkGetPhysicalDeviceMemoryProperties2;

		VmaAllocatorCreateFlags flags = VMA_ALLOCATOR_CREATE_BUFFER_DEVICE_ADDRESS_BIT;
		if (m_MemoryBudgetAvailable)
			flags |= VMA_ALLOCATOR_CREATE_EXT_MEMORY_BUDGET_BIT;

		const VmaAllocatorCreateInfo info{.flags = flags,
			.physicalDevice = m_PhysicalDevice,
			.device = m_Device,
			.pVulkanFunctions = &fns,
			.instance = m_Instance,
			.vulkanApiVersion = VK_API_VERSION_1_4};

		if (vmaCreateAllocator(&info, &m_Allocator) != VK_SUCCESS)
			return std::unexpected("vmaCreateAllocator failed");

		TF_CORE_INFO("VMA allocator created - VRAM budget {0}",
			m_MemoryBudgetAvailable ? "reported by the driver (VK_EXT_memory_budget)"
									: "estimated by VMA (VK_EXT_memory_budget unavailable)");
		return {};
	}

	void VulkanContext::QueryLimits()
	{
		auto chain = m_PhysicalDevice.getProperties2<vk::PhysicalDeviceProperties2, vk::PhysicalDeviceDescriptorIndexingProperties,
			vk::PhysicalDeviceMultiviewProperties, vk::PhysicalDeviceDriverProperties>();

		const auto& props = chain.get<vk::PhysicalDeviceProperties2>().properties;
		const auto& di = chain.get<vk::PhysicalDeviceDescriptorIndexingProperties>();
		const auto& mv = chain.get<vk::PhysicalDeviceMultiviewProperties>();
		const auto& driver = chain.get<vk::PhysicalDeviceDriverProperties>();

		const uint32_t deviceMax =
			std::min(di.maxDescriptorSetUpdateAfterBindSampledImages, di.maxPerStageDescriptorUpdateAfterBindSampledImages);

		m_Limits.MaxBindlessTextures = std::min(deviceMax, RHI::TF_BINDLESS_TEXTURE_BUDGET);
		m_Limits.MaxPushConstantSize = props.limits.maxPushConstantsSize;
		m_Limits.MinUniformBufferOffsetAlignment = props.limits.minUniformBufferOffsetAlignment;
		m_Limits.MinStorageBufferOffsetAlignment = props.limits.minStorageBufferOffsetAlignment;
		m_Limits.MaxSamplerAnisotropy = props.limits.maxSamplerAnisotropy;
		m_Limits.SupportsRobustness2 = m_Robustness2Avaiable;
		m_Limits.MaxMultiviewViews = mv.maxMultiviewViewCount;
		m_Limits.SupportsWideLines = m_WideLinesAvailable;
		m_Limits.SupportsSmoothLines = m_SmoothLinesAvailable;
		m_Limits.DeviceName = std::string(std::string_view(props.deviceName));
		m_Limits.DriverInfo = std::string(std::string_view(driver.driverInfo));

		TF_CORE_INFO("Bindless textures: {0} (device reports {1}, budget {2})", m_Limits.MaxBindlessTextures, deviceMax,
			RHI::TF_BINDLESS_TEXTURE_BUDGET);
		TF_CORE_INFO("Push constant max: {0} bytes", m_Limits.MaxPushConstantSize);
		TF_CORE_INFO("Max multiview views: {0}", m_Limits.MaxMultiviewViews);
		TF_CORE_INFO(
			"UBO/SSBO offset alignment: {0} / {1}", m_Limits.MinUniformBufferOffsetAlignment, m_Limits.MinStorageBufferOffsetAlignment);
		TF_CORE_INFO("Max sampler anisotropy: {0}", m_Limits.MaxSamplerAnisotropy);
		TF_CORE_INFO("Robustness2 available: {0}", m_Limits.SupportsRobustness2 ? "yes" : "no");
	}

	void VulkanContext::Shutdown()
	{
		if (m_Device)
			(void)m_Device.waitIdle();

		if (m_Allocator)
		{
			// VMA only asserts about this in a debug build; name the leak either way
			if (const uint64_t leaked = GPUMemoryTracker::GetTotalBytes(); leaked > 0)
				TF_CORE_ERROR("{0} bytes of GPU memory still allocated at allocator destruction - textures {1}, buffers {2}, "
							  "framebuffers {3}. Some static or cached owner outlived RenderDevice::Shutdown.",
					leaked, GPUMemoryTracker::GetBytes(GPUMemCategory::Textures), GPUMemoryTracker::GetBytes(GPUMemCategory::Buffers),
					GPUMemoryTracker::GetBytes(GPUMemCategory::Framebuffers));

			vmaDestroyAllocator(m_Allocator);
			m_Allocator = nullptr;
		}

		if (m_Device)
		{
			m_Device.destroy();
			m_Device = nullptr;
		}

		if (m_Messenger)
		{
			m_Instance.destroyDebugUtilsMessengerEXT(m_Messenger);
			m_Messenger = nullptr;
		}

		if (m_Instance)
		{
			m_Instance.destroy();
			m_Instance = nullptr;
		}
	}
}
