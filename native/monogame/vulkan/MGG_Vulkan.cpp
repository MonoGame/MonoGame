// MonoGame - Copyright (C) MonoGame Foundation, Inc
// This file is subject to the terms and conditions defined in
// file 'LICENSE.txt', which is part of this source code package.

#include "api_MGG.h"
#include "MGC_Config.h"

#include "mg_common.h"

#include "AlphaTestEffect.vk.mgfxo.h"
#include "BasicEffect.vk.mgfxo.h"
#include "DualTextureEffect.vk.mgfxo.h"
#include "EnvironmentMapEffect.vk.mgfxo.h"
#include "SkinnedEffect.vk.mgfxo.h"
#include "SpriteEffect.vk.mgfxo.h"
#include "mg_effect.h"
#include <sstream>

#define VULKAN_HPP_DISPATCH_LOADER_DYNAMIC 1
#define VULKAN_HPP_NO_EXCEPTIONS
#define VULKAN_HPP_TYPESAFE_CONVERSION 1


#if defined(__APPLE__)
#include <MoltenVK/mvk_vulkan.h>
#else
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#endif

#ifdef DEBUG
#define VK_EXT_debug_utils
#ifdef __APPLE__
#define MVK_CONFIG_DEBUG
#endif
#endif

#ifndef __APPLE__
#define VOLK_IMPLEMENTATION
#include <volk.h>
#endif

#define VMA_IMPLEMENTATION
#define VMA_STATIC_VULKAN_FUNCTIONS 1
#include <vk_mem_alloc.h>

#if defined(MG_SDL2)
#include <SDL_vulkan.h>
#include <SDL_syswm.h>
#include <SDL_events.h>
#endif

#ifdef _WIN32
#define NOMINMAX
#include <Windows.h>
#include <vulkan/vulkan_win32.h>
#elif defined(__APPLE__)
#include <CoreGraphics/CoreGraphics.h>
#include <vulkan/vulkan_macos.h>
#endif

#define VK_CHECK_RESULT(vkr)															\
{																						\
	VkResult _vkr = vkr;																\
	if (_vkr < VK_SUCCESS)																\
	{																					\
		fprintf(stderr, "Fatal : VkResult is %x in %s:%d", _vkr, __FILE__, __LINE__);	\
		assert(_vkr == VK_SUCCESS);														\
	}																					\
}

// Makes sense for 2026.
#define MGVK_MAX_MIPS 16

// TODO: We should expose this to C# somehow.
bool MGVK_ValidationEnabled = false;


#if defined(DEBUG)
template <typename... FmtArgs>
static void setObjectNameVariadic(
    VkDevice device, uint64_t object, VkObjectType type,
    const char* file, int line,
    const char* nameOrFormat, FmtArgs&&... fmtArgs)
{
    if (!device || !object || !vkSetDebugUtilsObjectNameEXT) return;

    const char* baseName = nullptr;
    char formattedNameBuffer[256];

    if constexpr (sizeof...(FmtArgs) > 0)
    {
        snprintf(formattedNameBuffer, sizeof(formattedNameBuffer), nameOrFormat, std::forward<FmtArgs>(fmtArgs)...);
        baseName = formattedNameBuffer;
    }
    else
    {
        baseName = nameOrFormat;
    }

    char finalName[256];
    snprintf(finalName, sizeof(finalName), "%s (%s:%d)", baseName, file, line);

    VkDebugUtilsObjectNameInfoEXT info = {};
    info.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_OBJECT_NAME_INFO_EXT;
    info.pNext = VK_NULL_HANDLE;
    info.objectType = type;
    info.objectHandle = object;
    info.pObjectName = finalName;

    vkSetDebugUtilsObjectNameEXT(device, &info);
}

#define VK_SET_OBJECT_NAME(device, object, type, ...) \
    setObjectNameVariadic(device, (uint64_t)(object), type, __FILE__, __LINE__, __VA_ARGS__)
#else
#define VK_SET_OBJECT_NAME(...) ((void)0)
#endif

template<class T>
T MG_AlignUp(T value, const T alignment)
{
	return (value + alignment - 1) & ~(alignment - 1);
}

struct MGVK_Program;

typedef uint32_t FrameCounter;


constexpr size_t MGVK_NUM_TARGETS = 4;

struct MGVK_TargetSet
{
    MGG_Texture* targets[MGVK_NUM_TARGETS] = { 0 };
	bool firstUse[MGVK_NUM_TARGETS] = { false };
	int numTargets = 0;
	std::optional<int> arraySlices[MGVK_NUM_TARGETS];
};

struct MGVK_TargetSetCache
{
	MGVK_TargetSet set;

	int width = 0;
	int height = 0;
	VkFramebuffer framebuffer = VK_NULL_HANDLE;
	VkRenderPass renderPass = VK_NULL_HANDLE;
    std::optional<VkImageView> arraySlicesViews[MGVK_NUM_TARGETS];
};

struct MGVK_PipelineState
{
	VkPrimitiveTopology topology = VK_PRIMITIVE_TOPOLOGY_POINT_LIST;

	MGVK_Program* program = nullptr;
	MGG_InputLayout* layout = nullptr;

	MGVK_TargetSetCache* targets = nullptr;

	MGG_BlendState* blendState = nullptr;
	MGG_RasterizerState* rasterizerState = nullptr;
	MGG_DepthStencilState* depthStencilState = nullptr;
};

struct MGVK_PipelineCache
{
	MGVK_PipelineState state;
	VkPipeline cache = VK_NULL_HANDLE;
};

struct MGVK_Program
{
	MGG_Shader* vertex;
	MGG_Shader* pixel;
	VkPipelineLayout layout;
};

struct MGVK_Frame
{
	bool is_recording = false;
	bool is_rendering = false;
	uint32_t image_index = -1;
	uint32_t uniformOffset = 0;
	MGG_Buffer* uniforms = nullptr;
	VkCommandBuffer commandBuffer = VK_NULL_HANDLE;
	VkSemaphore imageAcquiredSemaphore = VK_NULL_HANDLE;
	VkFence completedFence = VK_NULL_HANDLE;
};

struct MGVK_Swapchain
{
	MGG_Texture* texture = nullptr;
	VkSemaphore renderCompleteSemaphore = VK_NULL_HANDLE;
};

struct MGG_GraphicsAdapter
{
	VkInstance instance = nullptr;
	VkPhysicalDevice device = nullptr;
	VkPhysicalDeviceProperties properties = { 0 };
	VkPhysicalDeviceFeatures features = { 0 };
	VkPhysicalDeviceMemoryProperties memory = { 0 };

	MGG_DisplayMode current = { MGSurfaceFormat::Color, 0, 0 };

	std::vector<MGG_DisplayMode> modes;
};

struct MGG_Buffer
{
	FrameCounter frame = 0;

	MGG_Buffer* next = nullptr;

	MGBufferType type = MGBufferType::Vertex;

	int dataSize = 0;
	int actualSize = 0;
	bool dirty = false;

	uint8_t* push = nullptr;

	VkBuffer buffer = VK_NULL_HANDLE;
	VmaAllocation allocation = VK_NULL_HANDLE;

	uint8_t* mapped = nullptr;
};

struct MGVK_Transfer
{
	MGG_Texture* owner;
	VkCommandBuffer cmd;
	MGG_Buffer staging;
	VkFence done;
};


const int MAX_TEXTURE_SLOTS = 16;

struct MGG_GraphicsDevice
{
	VkInstance instance = VK_NULL_HANDLE;

	VkPhysicalDevice physicalDevice = VK_NULL_HANDLE;
	VkPhysicalDeviceProperties deviceProperties;
	VkPhysicalDeviceFeatures deviceFeatures;
	VkPhysicalDeviceMemoryProperties deviceMemoryProperties;
	bool customBorderColorSupported = false;

	VkDevice device = VK_NULL_HANDLE;

	std::recursive_mutex queueMutex;
	uint32_t graphicsQueueFamily = 0;
	VkQueue queue = VK_NULL_HANDLE;
	VkCommandPool cmdPool = VK_NULL_HANDLE;

	std::recursive_mutex transferMutex;
	VkCommandPool transferPool = VK_NULL_HANDLE;
	std::vector<MGVK_Transfer> pendingTransfers;

	VmaAllocator allocator = VK_NULL_HANDLE;

	FrameCounter frame = 0;
	FrameCounter frameIndex = 0;
	FrameCounter freeFrames = 0;
	FrameCounter swapchainCount = 0;

	std::vector<MGVK_Frame> frames;
	std::vector<MGVK_Swapchain> swapchains;

	uint32_t swapchainWidth = 0;
	uint32_t swapchainHeight = 0;
	uint32_t actualSwapchainWidth = 0;
	uint32_t actualSwapchainHeight = 0;
	VkFormat colorFormat = VK_FORMAT_UNDEFINED;
	VkFormat depthFormat = VK_FORMAT_UNDEFINED;
	int32_t multiSampleCount = 0;

	bool inRenderPass = false;
	bool renderTargetDirty = false;

	VkViewport viewport = { 0 };
	VkRect2D scissor = { 0 };
	bool scissorDirty = false;

#if defined(MG_SDL2)
	SDL_Window* window = nullptr;
#else
#error Not Implemented
#endif
	VkSurfaceKHR surface = VK_NULL_HANDLE;
	VkSwapchainKHR swapchain = VK_NULL_HANDLE;
	int syncInterval = 0;

	uint64_t vertexBuffersDirty = 0xFFFFFFFF;
	MGG_Buffer* vertexBuffers[8] = { 0 };
	uint32_t vertexOffsets[8] = { 0 };

	MGG_Buffer* indexBuffer = nullptr;
	MGIndexElementSize indexBufferSize = MGIndexElementSize::SixteenBits;

	uint64_t currentTextureId = 1;
	uint64_t currentSamplerId = 1;
	MGG_Texture* textures[(mgint)MGShaderStage::Count][MAX_TEXTURE_SLOTS] = { 0 };
	MGG_SamplerState* samplers[(mgint)MGShaderStage::Count][MAX_TEXTURE_SLOTS] = { 0 };
	uint32_t textureSamplerDirty = 0;
	MGG_Texture* nullTexture[3];

	bool blendFactorDirty = false;
	float blendFactor[4] = { 0 };

	uint32_t currentShaderId = 0;
	MGG_Shader* shaders[(mgint)MGShaderStage::Count] = { 0 };
	bool shaderDirty = false;
	std::map<uint64_t, MGVK_Program*> shader_programs;
	std::vector<MGG_Shader*> all_shaders;

	VkPipelineCache pipelineCache = VK_NULL_HANDLE;
	std::map<uint32_t, MGVK_PipelineCache> pipelines;

	std::map<uint32_t, MGG_BlendState*> blendStates;
	std::map<uint32_t, MGG_RasterizerState*> rasterizerStates;
	std::map<uint32_t, MGG_DepthStencilState*> depthStencilStates;

	MGVK_TargetSet targets;
	std::map<uint32_t, MGVK_TargetSetCache*> targetCache;


	//
	bool pipelineStateDirty = false;
	MGVK_PipelineState pipelineState;

	MGG_Buffer* uniforms[2] = { nullptr, nullptr };
	uint32_t uniformsDirty = 0;

	VkDescriptorSet descriptorSets[2] = { 0 };
	uint32_t dynamicOffsets[2] = { 0 };

	// Some needed limits.
	VkDeviceSize minUniformBufferOffsetAlignment = 0;

	std::queue<MGG_Buffer*> destroyBuffers;
	std::queue<MGG_Texture*> destroyTextures;
	std::queue<MGG_BlendState*> destroyBlendStates;
	std::queue<MGG_RasterizerState*> destroyRasterizerStates;
	std::queue<MGG_DepthStencilState*> destroyDepthStencilStates;
	std::queue<MGG_SamplerState*> destroySamplers;

	MGG_Buffer* discarded = nullptr;
	MGG_Buffer* pending = nullptr;
	MGG_Buffer* free = nullptr;

	std::vector<MGG_Buffer*> all_buffers;
	std::vector<MGG_Texture*> all_textures;

	std::vector<MGG_OcclusionQuery*> deferredOcclusionQueries;
};

struct MGG_Texture
{
	FrameCounter writeFrame = -1;
	FrameCounter frame = 0;

	MGTextureType type = MGTextureType::_2D;
	MGSurfaceFormat format = MGSurfaceFormat::Color;

	MGRenderTargetUsage usage = MGRenderTargetUsage::PlatformContents;

	mgbool isTarget = false;
	mgbool isSwapchain = false;
	mgbool isExternal = false;

	mgint multiSampleCount = 0;

	uint64_t id = 0;
	VkImageCreateInfo info;

	VkImage image = VK_NULL_HANDLE;
	VmaAllocation allocation = VK_NULL_HANDLE;

	VkImage msImage = VK_NULL_HANDLE;
	VmaAllocation msAllocation = VK_NULL_HANDLE;

	VkImageLayout layouts[MGVK_MAX_MIPS];
	VkImageLayout optimal_layout = VK_IMAGE_LAYOUT_GENERAL;

	uint64_t lastWriteTimeline = 0;

	void* mappedAddr = nullptr;

	VkImageView view = VK_NULL_HANDLE;
	VkImageView target_view = VK_NULL_HANDLE;
	VkImageView resolve_view = VK_NULL_HANDLE;

	MGDepthFormat depthFormat = MGDepthFormat::None;
	MGG_Texture* depthTexture = nullptr;
};

struct MGG_InputLayout
{
	std::vector<VkVertexInputAttributeDescription> attributes;
	std::vector<VkVertexInputBindingDescription> bindings;
};

struct MGVK_DescriptorInfo
{
	FrameCounter frame;
	VkDescriptorSet set;
};


struct MGG_Shader
{
	uint32_t id;

	MGShaderStage stage;

	VkShaderModule module;
	VkDescriptorSetLayout setLayout;

	std::vector<VkDescriptorSetLayoutBinding> bindings;

	VkWriteDescriptorSet* writes;
	VkDescriptorBufferInfo* bufferInfo;
	VkDescriptorImageInfo* imageInfo;
	MGTextureType textureTypes[MAX_TEXTURE_SLOTS];

	mguint uniformSlots;
	mguint textureSlots;
	mguint samplerSlots;

	VkDescriptorPoolCreateInfo* poolInfo;
	VkDescriptorPool pool;

	std::queue<MGVK_DescriptorInfo*> freeSets;
	std::map<uint32_t, MGVK_DescriptorInfo*> usedSets;
};

struct MGVK_BindingInfo
{
	VkDescriptorType type;
	mguint slot;
	mguint binding;
	MGG_Shader* shader;
};

struct MGG_BlendState
{
	FrameCounter frame;
	mguint hash;
	mgint refs;
	VkPipelineColorBlendStateCreateInfo info;
	VkPipelineColorBlendAttachmentState attachments[4];
};

struct MGG_DepthStencilState
{
	FrameCounter frame;
	mguint hash;
	mgint refs;
	VkPipelineDepthStencilStateCreateInfo info;
};

struct MGG_RasterizerState
{
	FrameCounter frame;
	mguint hash;
	mgint refs;
	VkPipelineRasterizationStateCreateInfo info;
	mgbool scissorTestEnable;
	mgbool multiSampleAntiAlias;
};

struct MGG_SamplerState
{
	uint64_t id;
	VkSampler sampler;
	MGG_SamplerState_Info info;
};

struct MGG_OcclusionQuery
{
	VkQueryPool queryPool = VK_NULL_HANDLE;
	mgbool isComplete = false;
	mgbool inBeginEndBlock = false;
	mgint pixelCount = 0;
	mgbool gpuHasBegun = false;
};

struct MGG_GraphicsSystem
{
	VkInstance instance;
	mgbool supportsPhysicalDeviceProperties2EXT;
	VkDebugUtilsMessengerEXT debugMessenger = VK_NULL_HANDLE;
	std::vector<MGG_GraphicsAdapter*> adapters;
};


static void MGVK_BufferCopyAndFlush(MGG_GraphicsDevice* device, MGG_Buffer* buffer, int destOffset, mgbyte* data, int dataBytes);
static MGG_Buffer* MGVK_Buffer_Create(MGG_GraphicsDevice* device, MGBufferType type, mgint sizeInBytes, bool no_push);
static void MGVK_DestroyPipelines(MGG_GraphicsDevice* device, std::function<bool(const MGVK_PipelineState&)> compare);
static void MGVK_DestroyFrameResources(MGG_GraphicsDevice* device, FrameCounter currentFrame, mgbyte free_all);
static bool MGVK_UpdateRenderPass(MGG_GraphicsDevice* device, FrameCounter currentFrame, VkCommandBuffer commandBuffer);
static VkCommandBuffer MGVK_BeginNewCommandBuffer(MGG_GraphicsDevice* device, VkCommandPool pool = VK_NULL_HANDLE);
static void MGVK_ExecuteAndFreeCommandBuffer(MGG_GraphicsDevice* device, VkCommandBuffer commandBuffer, VkCommandPool pool = VK_NULL_HANDLE);
static void MGVK_ProcessDescriptorCaches(MGG_GraphicsDevice* device, FrameCounter currentFrame);
static void MGVK_CmdTransitionImageLayout(
	VkCommandBuffer cmd,
	VkImage image,
	VkImageLayout oldLayout,
	VkImageLayout newLayout,
	VkImageAspectFlags aspectMask,
	uint32_t baseMipLevel = 0,
	uint32_t levelCount = 1,
	uint32_t baseArrayLayer = 0,
	uint32_t layerCount = 1);
static void MGVK_FlushCommands(MGG_GraphicsDevice* device, MGVK_Frame& frame);
static void MGVK_PrepareFrame(MGG_GraphicsDevice* device);
static void MGVK_CleanupPendingTransfers(MGG_GraphicsDevice* device);
static void MGVK_WaitPendingTransfers(MGG_GraphicsDevice* device, MGG_Texture* texture);


static VkSampleCountFlagBits ToVkSampleCount(mgint multiSampleCount)
{
    switch (multiSampleCount)
    {
		case 0:
        case 1:
            return VK_SAMPLE_COUNT_1_BIT;
        case 2:
            return VK_SAMPLE_COUNT_2_BIT;
        case 4:
            return VK_SAMPLE_COUNT_4_BIT;
        case 8:
            return VK_SAMPLE_COUNT_8_BIT;
        case 16:
            return VK_SAMPLE_COUNT_16_BIT;
        case 32:
            return VK_SAMPLE_COUNT_32_BIT;
        case 64:
            return VK_SAMPLE_COUNT_64_BIT;
        default:
            assert(!"Unsupported sample count!");
            return VK_SAMPLE_COUNT_1_BIT;
    }
}

static VkFormat ToVkFormat(MGSurfaceFormat format)
{
	switch (format)
	{
	case MGSurfaceFormat::Color:
		return VK_FORMAT_R8G8B8A8_UNORM;
	case MGSurfaceFormat::Bgr565:
		return VK_FORMAT_B5G6R5_UNORM_PACK16;
	case MGSurfaceFormat::Bgra5551:
		return VK_FORMAT_B5G5R5A1_UNORM_PACK16;
	case MGSurfaceFormat::Bgra4444:
		return VK_FORMAT_A4R4G4B4_UNORM_PACK16;
	case MGSurfaceFormat::Dxt1:
		return VK_FORMAT_BC1_RGB_UNORM_BLOCK;
	case MGSurfaceFormat::Dxt3:
		return VK_FORMAT_BC2_UNORM_BLOCK;
	case MGSurfaceFormat::Dxt5:
		return VK_FORMAT_BC3_UNORM_BLOCK;
	case MGSurfaceFormat::NormalizedByte2:
		return VK_FORMAT_R8G8_UNORM;
	case MGSurfaceFormat::NormalizedByte4:
		return VK_FORMAT_R8G8B8A8_UNORM;
	case MGSurfaceFormat::Rgba1010102:
		return VK_FORMAT_A2R10G10B10_UNORM_PACK32;
	case MGSurfaceFormat::Rg32:
		return VK_FORMAT_R16G16_UNORM;
	case MGSurfaceFormat::Rgba64:
		return VK_FORMAT_R16G16B16A16_UNORM;
	case MGSurfaceFormat::Alpha8:
		return VK_FORMAT_R8_UNORM;
	case MGSurfaceFormat::Single:
		return VK_FORMAT_R32_SFLOAT;
	case MGSurfaceFormat::Vector2:
		return VK_FORMAT_R32G32_SFLOAT;
	case MGSurfaceFormat::Vector4:
		return VK_FORMAT_R32G32B32A32_SFLOAT;
	case MGSurfaceFormat::HalfSingle:
		return VK_FORMAT_R32G32B32A32_SFLOAT;
	case MGSurfaceFormat::HalfVector2:
		return VK_FORMAT_R16G16_SFLOAT;
	case MGSurfaceFormat::HalfVector4:
		return VK_FORMAT_R16G16B16A16_SFLOAT;
	case MGSurfaceFormat::HdrBlendable:
		return VK_FORMAT_R16G16B16A16_SFLOAT;
	case MGSurfaceFormat::Bgr32:
		return VK_FORMAT_B8G8R8A8_UNORM;
	case MGSurfaceFormat::Bgra32:
		return VK_FORMAT_B8G8R8A8_UNORM;
	case MGSurfaceFormat::ColorSRgb:
		return VK_FORMAT_R8G8B8A8_SRGB;
	case MGSurfaceFormat::Bgr32SRgb:
		return VK_FORMAT_B8G8R8A8_SRGB;
	case MGSurfaceFormat::Bgra32SRgb:
		return VK_FORMAT_B8G8R8A8_SRGB;
	case MGSurfaceFormat::Dxt1SRgb:
		return VK_FORMAT_BC1_RGB_SRGB_BLOCK;
	case MGSurfaceFormat::Dxt3SRgb:
		return VK_FORMAT_BC2_SRGB_BLOCK;
	case MGSurfaceFormat::Dxt5SRgb:
		return VK_FORMAT_BC3_SRGB_BLOCK;
	case MGSurfaceFormat::Dxt1a:
		return VK_FORMAT_BC1_RGBA_UNORM_BLOCK;
	default:
		assert(0);
	}
}

static VkFormat ToVkFormat(MGDepthFormat format)
{
	switch (format)
	{
	case MGDepthFormat::Depth16:
		return VkFormat::VK_FORMAT_D16_UNORM;
	case MGDepthFormat::Depth24:
	case MGDepthFormat::Depth24Stencil8:
#if defined(__APPLE__)
		return VkFormat::VK_FORMAT_D32_SFLOAT_S8_UINT;
#else
		return VkFormat::VK_FORMAT_D24_UNORM_S8_UINT;
#endif
	default:
		return VkFormat::VK_FORMAT_UNDEFINED;
	}
}

static VkFormat ToVkFormat(MGVertexElementFormat format)
{
	switch (format)
	{
	case MGVertexElementFormat::Single:
		return VK_FORMAT_R32_SFLOAT;
	case MGVertexElementFormat::Vector2:
		return VK_FORMAT_R32G32_SFLOAT;
	case MGVertexElementFormat::Vector3:
		return VK_FORMAT_R32G32B32_SFLOAT;
	case MGVertexElementFormat::Vector4:
		return VK_FORMAT_R32G32B32A32_SFLOAT;
	case MGVertexElementFormat::Color:
		return VK_FORMAT_R8G8B8A8_UNORM;
	case MGVertexElementFormat::Byte4:
		return VK_FORMAT_R8G8B8A8_UINT;
	case MGVertexElementFormat::Short2:
		return VK_FORMAT_R16G16_SINT;
	case MGVertexElementFormat::Short4:
		return VK_FORMAT_R16G16B16A16_SINT;
	case MGVertexElementFormat::NormalizedShort2:
		return VK_FORMAT_R16G16_SNORM;
	case MGVertexElementFormat::NormalizedShort4:
		return VK_FORMAT_R16G16B16A16_SNORM;
	case MGVertexElementFormat::HalfVector2:
		return VK_FORMAT_R16G16_SFLOAT;
	case MGVertexElementFormat::HalfVector4:
		return VK_FORMAT_R16G16B16A16_SFLOAT;
	default:
		assert(0);
	}
}

static VkPrimitiveTopology ToVkPrimitiveTopology(MGPrimitiveType type)
{
	switch (type)
	{
	case MGPrimitiveType::TriangleList:
		return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
	case MGPrimitiveType::TriangleStrip:
		return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;
	case MGPrimitiveType::LineList:
		return VK_PRIMITIVE_TOPOLOGY_LINE_LIST;
	case MGPrimitiveType::LineStrip:
		return VK_PRIMITIVE_TOPOLOGY_LINE_STRIP;
	case MGPrimitiveType::PointList:
		return VK_PRIMITIVE_TOPOLOGY_POINT_LIST;
	default:
		assert(0);
	}
}

static VkImageViewType ToVkImageViewType(MGTextureType type, int layerCount = 1)
{
	switch (type)
	{
	case MGTextureType::_2D:
		return layerCount > 1 ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D;
	case MGTextureType::_3D:
		return VK_IMAGE_VIEW_TYPE_3D;
	case MGTextureType::Cube:
		return VK_IMAGE_VIEW_TYPE_CUBE;
	default:
		assert(0);
	}
}

static VkImageType ToVkImageType(MGTextureType type)
{
	switch (type)
	{
	case MGTextureType::_2D:
		return VK_IMAGE_TYPE_2D;
	case MGTextureType::_3D:
		return VK_IMAGE_TYPE_3D;
	case MGTextureType::Cube:
		return VK_IMAGE_TYPE_2D; // Cube maps are treated as 2D images with cube view.
	default:
		assert(0);
	}
}

static VkImageCreateFlags ToVkImageCreateFlags(MGTextureType type)
{
	switch (type)
	{
	case MGTextureType::Cube:
		return VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;
	}
	return 0;
}

static VkImageAspectFlags DetermineAspectMask(VkFormat format)
{
	VkImageAspectFlags result = (VkImageAspectFlags)0;
	switch (format) {
		// Depth
	case VK_FORMAT_D16_UNORM:
	case VK_FORMAT_X8_D24_UNORM_PACK32:
	case VK_FORMAT_D32_SFLOAT:
		result = VK_IMAGE_ASPECT_DEPTH_BIT;
		break;
		// Stencil
	case VK_FORMAT_S8_UINT:
		result = VK_IMAGE_ASPECT_STENCIL_BIT;
		break;
		// Depth/Stencil
	case VK_FORMAT_D16_UNORM_S8_UINT:
	case VK_FORMAT_D24_UNORM_S8_UINT:
	case VK_FORMAT_D32_SFLOAT_S8_UINT:
		result = VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
		break;
		// Undefined
	case VK_FORMAT_UNDEFINED:
		break;
		// Assume everything else is Color
	default:
		result = VK_IMAGE_ASPECT_COLOR_BIT;
		break;
	}
	return result;
}

bool AreValidationLayersSupported()
{
	uint32_t layerCount;
	vkEnumerateInstanceLayerProperties(&layerCount, nullptr);

	std::vector<VkLayerProperties> availableLayers(layerCount);
	vkEnumerateInstanceLayerProperties(&layerCount, availableLayers.data());

	for (const auto& layerProperties : availableLayers)
	{
		if (strcmp("VK_LAYER_KHRONOS_validation", layerProperties.layerName) == 0)
			return true;
	}

	return false;
}

static bool SupportsExtension(const std::vector<VkExtensionProperties>& supportedExtensions, const char* extensionName)
{
	for (const auto& extension : supportedExtensions)
	{
		if (strcmp(extension.extensionName, extensionName) == 0)
			return true;
	}

	return false;
}

MGG_GraphicsSystem* MGG_GraphicsSystem_Create()
{
#ifndef __APPLE__
	printf("Initializing volk.\n");
	auto err = volkInitialize();
	if (err != VK_SUCCESS)
	{
		printf("Failed to initialize volk!\n");
		return nullptr;
	}
#else
	auto err = VK_SUCCESS;
#endif

	VkApplicationInfo app_info = { VK_STRUCTURE_TYPE_APPLICATION_INFO };
	app_info.pNext = nullptr;
	app_info.apiVersion = VK_API_VERSION_1_0;

	// TODO: pass these thru from C# is more flexible!
	app_info.applicationVersion = VK_MAKE_VERSION(1, 0, 0);
	app_info.engineVersion = VK_MAKE_VERSION(1, 0, 0);
	app_info.pApplicationName = "Unknown";
	app_info.pEngineName = "MonoGame";

	std::vector<VkExtensionProperties> supportedInstanceExtensions;
	{
		uint32_t count;
		vkEnumerateInstanceExtensionProperties(nullptr, &count, nullptr);

		fflush(stdout);
		printf("Found %u Vulkan instance extensions.\n", count);
		fflush(stdout);

		supportedInstanceExtensions.resize(count);

		vkEnumerateInstanceExtensionProperties(nullptr, &count, supportedInstanceExtensions.data());

		fflush(stdout);
		printf("Supported Vulkan instance extensions:\n");
		for (const auto& ext : supportedInstanceExtensions)
		{
			printf("- %s\n", ext.extensionName);
		}
		fflush(stdout);
	}

	std::vector<const char*> instanceExtensions;
#if defined(MG_SDL2)
	{
		uint32_t count = 0;
		if (SDL_Vulkan_GetInstanceExtensions(nullptr, &count, nullptr))
		{
			fflush(stdout);
			printf("Found %u Vulkan instance extensions required by SDL.\n", count);
			fflush(stdout);

			instanceExtensions.resize(count);

			// This call returns the extensions that SDL needs for the created instance.
			if (SDL_Vulkan_GetInstanceExtensions(nullptr, &count, instanceExtensions.data()))
			{
				fflush(stdout);
				printf("Retrieved Vulkan instance extensions required by SDL:\n");
				for (const auto& ext : instanceExtensions)
				{
					printf("- %s\n", ext);
				}
				fflush(stdout);
			}
			else
			{
				fflush(stdout);
				printf("SDL_Vulkan_GetInstanceExtensions failed to populate: %s\n", SDL_GetError());
				fflush(stdout);

				return nullptr;
			}
		}
		else
		{
			fflush(stdout);
			printf("SDL_Vulkan_GetInstanceExtensions failed to get count: %s\n", SDL_GetError());
			fflush(stdout);

			return nullptr;
		}
	}
#endif

	// Check instance-level extensions support or if they are core in this instance
	uint32_t version;
	err = vkEnumerateInstanceVersion(&version);
	if (err != VK_SUCCESS)
	{
		printf("Failed to retrieve Vulkan instance version!\n");
		return nullptr;
	}

	printf("Vulkan instance version: %d.%d.%d\n", VK_API_VERSION_MAJOR(version), VK_API_VERSION_MINOR(version), VK_API_VERSION_PATCH(version));

	// This extension should be widely supported (~89% of systems according to https://vulkan.gpuinfo.org/listinstanceextensions.php?platform=all)
	// This extension is used to initialize the VK_EXT_custom_border_color (which therefore won't be supported if absent)
	bool supportsProperties2EXT = false;
	if (SupportsExtension(supportedInstanceExtensions, VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME))
	{
		supportsProperties2EXT = true;
		instanceExtensions.push_back(VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME);
	}
	else
	{
		printf("%s is not supported by this instance! VK_EXT_custom_border_color will not be supported either.\n", VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME);
	}

	//instanceExtensions.push_back(VK_GOOGLE_HLSL_FUNCTIONALITY_1_EXTENSION_NAME);

	std::vector<const char*> enabledLayers;

	if (MGVK_ValidationEnabled)
	{
		// This extension has a very poor support on Android (less than 25%). Chances are that DEBUG builds won't work on Android.
		if (SupportsExtension(supportedInstanceExtensions, VK_EXT_DEBUG_UTILS_EXTENSION_NAME))
		{
			instanceExtensions.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
		}
		else
		{
			printf("%s is not supported by this instance. Labeling Vulkan object will not be possible.\n", VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
		}

		if (AreValidationLayersSupported())
		{
			enabledLayers.push_back("VK_LAYER_KHRONOS_validation");
			printf("Validation layers are enabled (performances will be drastically impacted). To run without validation layers, please use a RELEASE build or uninstall the Vulkan SDK.\n");
		}
		else
			printf("Validation layers aren't supported (you might want to install the Vulkan SDK to support them).\n");
	}

	// Enable instance extensions requested by the game.
	const char* requestedInstanceExtensionsSetting = MGC_Config_GetString(MGPlatformConfigKey::VulkanInstanceExtensions);
	std::vector<std::string> requestedInstanceExtensions;
	if (requestedInstanceExtensionsSetting != nullptr && requestedInstanceExtensionsSetting[0] != '\0')
	{
		std::stringstream ss(requestedInstanceExtensionsSetting);
		std::string ext;

		while (ss >> ext)
		{
			requestedInstanceExtensions.push_back(ext);
		}

		for (const auto& extensionString : requestedInstanceExtensions)
		{
			bool found = false;
			for (auto existingInstanceExtension : instanceExtensions)
			{
				if (strcmp(existingInstanceExtension, extensionString.c_str()) == 0)
				{
					found = true;
					break;
				}
			}
			if (!found)
			{
				instanceExtensions.push_back(extensionString.c_str());
			}
		}
	}

	VkInstanceCreateInfo instance_create_info = { VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO };
	instance_create_info.pApplicationInfo = &app_info;
	instance_create_info.enabledExtensionCount = instanceExtensions.size();
	instance_create_info.ppEnabledExtensionNames = instanceExtensions.data();
	instance_create_info.enabledLayerCount = enabledLayers.size();
	instance_create_info.ppEnabledLayerNames = enabledLayers.data();
	instance_create_info.pNext = nullptr;

	VkInstance instance = VK_NULL_HANDLE;

	err = vkCreateInstance(&instance_create_info, nullptr, &instance);
	if (err != VK_SUCCESS)
	{
		printf("Failed to create Vulkan instance!\n");
		return nullptr;
	}

#ifndef __APPLE__
	volkLoadInstance(instance);
#endif

	auto system = new MGG_GraphicsSystem();
	system->instance = instance;
	system->supportsPhysicalDeviceProperties2EXT = supportsProperties2EXT;

	// Gather the physical devices.
	{
		uint32_t count = 0;
		VkResult res = vkEnumeratePhysicalDevices(system->instance, &count, NULL);
		if (res == VK_SUCCESS)
		{
			std::vector<VkPhysicalDevice> gpus;
			gpus.resize(count);

			res = vkEnumeratePhysicalDevices(system->instance, &count, gpus.data());
			if (res == VK_SUCCESS)
			{
				for (const auto& gpu : gpus)
				{
					auto adapter = new MGG_GraphicsAdapter();
					adapter->device = gpu;

					vkGetPhysicalDeviceProperties(adapter->device, &adapter->properties);
					vkGetPhysicalDeviceFeatures(adapter->device, &adapter->features);
					vkGetPhysicalDeviceMemoryProperties(adapter->device, &adapter->memory);

					system->adapters.push_back(adapter);
				}
			}
		}
	}

	return system;
}

void MGG_GraphicsSystem_Destroy(MGG_GraphicsSystem* system)
{
	assert(system != nullptr);

    // Clean up all adapters
    for (auto adapter : system->adapters)
    {
        delete adapter;
    }
    system->adapters.clear();

    // Destroy the Vulkan instance
	if (system->instance)
	{
		vkDestroyInstance(system->instance, nullptr);
	}

	delete system;
}

MGG_GraphicsAdapter* MGG_GraphicsAdapter_Get(MGG_GraphicsSystem* system, mgint index)
{
	if (index < 0 || index >= system->adapters.size())
		return nullptr;

	return system->adapters[index];
}

void MGG_GraphicsAdapter_GetInfo(MGG_GraphicsAdapter* adapter, MGG_GraphicsAdaptor_Info& info)
{
	assert(adapter != nullptr);

	info.DeviceName = adapter->properties.deviceName;
	info.DeviceId = adapter->properties.deviceID;
	info.Revision = adapter->properties.driverVersion;
	info.VendorId = adapter->properties.vendorID;

	// TODO: Should we be generating a description?
	// Is there a description somewhere for us to get?
	static const char* description = "";
	info.Description = (void*)description;

	info.SubSystemId = 0;
	info.MonitorHandle = 0;

	// Get the number of display modes for the primary display
	int displayIndex = 0; // Primary display
	int numModes = SDL_GetNumDisplayModes(displayIndex);

	if (adapter->modes.size() == 0 && numModes > 0)
	{
		// Enumerate available display modes
		for (int i = 0; i < numModes; i++)
		{
			SDL_DisplayMode mode;
			if (SDL_GetDisplayMode(displayIndex, i, &mode) == 0)
			{
				MGG_DisplayMode displayMode;
				displayMode.width = mode.w;
				displayMode.height = mode.h;
				displayMode.format = MGSurfaceFormat::Color;

				bool found = false;
				for (auto m : adapter->modes)
				{
					if (m.width == displayMode.width &&
						m.height == displayMode.height)
					{
						found = true;
						break;
					}
				}

				if (!found)
					adapter->modes.push_back(displayMode);
			}
		}
	}

	// Get current display mode
	SDL_DisplayMode currentMode;
	if (SDL_GetCurrentDisplayMode(displayIndex, &currentMode) == 0)
	{
		info.CurrentDisplayMode.width = currentMode.w;
		info.CurrentDisplayMode.height = currentMode.h;
		info.CurrentDisplayMode.format = MGSurfaceFormat::Color;
	}
	else
	{
		// Fallback to desktop display mode
		SDL_DisplayMode desktopMode;
		if (SDL_GetDesktopDisplayMode(displayIndex, &desktopMode) == 0)
		{
			info.CurrentDisplayMode.width = desktopMode.w;
			info.CurrentDisplayMode.height = desktopMode.h;
			info.CurrentDisplayMode.format = MGSurfaceFormat::Color;
		}
		else
		{
			// Final fallback
			info.CurrentDisplayMode.width = 1920;
			info.CurrentDisplayMode.height = 1080;
			info.CurrentDisplayMode.format = MGSurfaceFormat::Color;
		}
	}
	info.DisplayModeCount = adapter->modes.size();
	info.DisplayModes = adapter->modes.data();
}

static void mggCreateImage(MGG_GraphicsDevice* device, VkImageCreateInfo* info, MGG_Texture* texture)
{
	VmaAllocationCreateInfo allocInfo = {};
	allocInfo.usage = VMA_MEMORY_USAGE_GPU_ONLY;
	VkResult res = vmaCreateImage(device->allocator, info, &allocInfo, &texture->image, &texture->allocation, nullptr);
	VK_CHECK_RESULT(res);
}

static MGG_Texture* CreateDepthTexture(MGG_GraphicsDevice* device, VkFormat format, uint32_t width, uint32_t height, mgint multiSampleCount)
{
	// TODO: Could convert this into a
	// general image creation method.

	MGG_Texture* texture = new MGG_Texture;
	memset(texture, 0, sizeof(MGG_Texture));
	texture->id = ++device->currentTextureId;

	VkImageCreateInfo& create_info = texture->info;
	create_info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
	create_info.imageType = VK_IMAGE_TYPE_2D;
	create_info.format = format;
	create_info.extent = { width, height, 1 };
	create_info.mipLevels = 1;
	create_info.arrayLayers = 1;
    create_info.samples = ToVkSampleCount(multiSampleCount);
	create_info.tiling = VK_IMAGE_TILING_OPTIMAL;
	create_info.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
	create_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
	create_info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

	texture->multiSampleCount = multiSampleCount;
	texture->layouts[0] = VK_IMAGE_LAYOUT_UNDEFINED;
	texture->optimal_layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
	VkImageLayout optimalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    VkImageAspectFlags aspectMask = DetermineAspectMask(format);

	mggCreateImage(device, &create_info, texture);
    VK_SET_OBJECT_NAME(device->device, texture->image, VK_OBJECT_TYPE_IMAGE, "CreateDepthTexture::texture.image");

	{
		std::lock_guard lock(device->transferMutex);

		VkCommandBuffer cmd = MGVK_BeginNewCommandBuffer(device, device->transferPool);
		MGVK_CmdTransitionImageLayout(
			cmd,
			texture->image,
			VK_IMAGE_LAYOUT_UNDEFINED,
			optimalLayout,
			aspectMask
		);

		MGVK_ExecuteAndFreeCommandBuffer(device, cmd, device->transferPool);
	}

	texture->layouts[0] = optimalLayout;
    texture->optimal_layout = optimalLayout;

	texture->writeFrame = -1;

	return texture;
}

static VkImageView CreateImageView(MGG_GraphicsDevice* device, MGG_Texture* texture, uint32_t level_count)
{
	VkFormat format = texture->info.format;
	uint32_t layer_count = texture->info.arrayLayers;

	VkImageAspectFlags aspect_mask = DetermineAspectMask(format);

	VkImageViewCreateInfo image_view_create_info = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
	if (texture->msImage && texture->multiSampleCount)
		image_view_create_info.image = texture->msImage;
	else
		image_view_create_info.image = texture->image;
	image_view_create_info.viewType = ToVkImageViewType(texture->type, layer_count);
	image_view_create_info.format = format;
	image_view_create_info.subresourceRange.aspectMask = aspect_mask;
	image_view_create_info.subresourceRange.baseMipLevel = 0;
	image_view_create_info.subresourceRange.levelCount = level_count;
	image_view_create_info.subresourceRange.baseArrayLayer = 0;
	image_view_create_info.subresourceRange.layerCount = layer_count;

	VkImageView view;
	VkResult res = vkCreateImageView(device->device, &image_view_create_info, NULL, &view);
	VK_CHECK_RESULT(res);

	return view;
}

static void MGVK_EndRenderPass(MGG_GraphicsDevice* device, VkCommandBuffer cmd_buffer)
{
    if (!device->inRenderPass)
        return;

    vkCmdEndRenderPass(cmd_buffer);
    device->inRenderPass = false;
}

static void MGVK_FlushCommands(MGG_GraphicsDevice* device, MGVK_Frame& frame)
{
	MGVK_EndRenderPass(device, frame.commandBuffer);

	VkResult res = vkEndCommandBuffer(frame.commandBuffer);
	VK_CHECK_RESULT(res);

	VkFence renderFence;
	{
		VkFenceCreateInfo fenceCreateInfo = {};
		fenceCreateInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
		fenceCreateInfo.flags = 0;
		vkCreateFence(device->device, &fenceCreateInfo, nullptr, &renderFence);
		VK_SET_OBJECT_NAME(device->device, renderFence, VK_OBJECT_TYPE_FENCE, "MGVK_FlushCommands.renderFence");
	}

	VkSubmitInfo submitInfo = {};
	submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
	submitInfo.commandBufferCount = 1;
	submitInfo.pCommandBuffers = &frame.commandBuffer;
	{
		std::lock_guard lock(device->queueMutex);
		vkQueueSubmit(device->queue, 1, &submitInfo, renderFence);
	}
	vkWaitForFences(device->device, 1, &renderFence, VK_TRUE, UINT64_MAX);
	vkDestroyFence(device->device, renderFence, nullptr);
}

static void MGVK_BufferCreate(MGG_GraphicsDevice* device, int sizeInBytes, VkBufferUsageFlags usage, VmaMemoryUsage flags, MGG_Buffer* buffer)
{
	VkBufferCreateInfo bufferInfo = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
	bufferInfo.size = sizeInBytes;
	bufferInfo.usage = usage;
	bufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

	VmaAllocationCreateInfo allocInfo = {};
	allocInfo.usage = flags;

	VkResult res = vmaCreateBuffer(device->allocator, &bufferInfo, &allocInfo, &buffer->buffer, &buffer->allocation, nullptr);
	VK_CHECK_RESULT(res);
	VK_SET_OBJECT_NAME(device->device, buffer->buffer, VK_OBJECT_TYPE_BUFFER, "MGG_Buffer.buffer");
}

static VkBufferUsageFlags ToUsage(MGBufferType type)
{
	VkBufferUsageFlags usage;
	switch (type)
	{
	case MGBufferType::Index:
		return VK_BUFFER_USAGE_INDEX_BUFFER_BIT;
		break;
	case MGBufferType::Vertex:
		return VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
		break;
	case MGBufferType::Constant:
		return VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
		break;
	default:
		assert(0);
	}
}

static VkCommandBuffer MGVK_BeginNewCommandBuffer(MGG_GraphicsDevice* device, VkCommandPool pool)
{
	VkCommandBufferAllocateInfo allocInfo = {};
	allocInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
	allocInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
	allocInfo.commandPool = pool ? pool : device->cmdPool;
	allocInfo.commandBufferCount = 1;

	VkCommandBuffer commandBuffer;
	vkAllocateCommandBuffers(device->device, &allocInfo, &commandBuffer);
	VK_SET_OBJECT_NAME(device->device, commandBuffer, VK_OBJECT_TYPE_COMMAND_BUFFER, "MGVK_BeginNewCommandBuffer::commandBuffer");

	VkCommandBufferBeginInfo beginInfo = {};
	beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
	beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;

	vkBeginCommandBuffer(commandBuffer, &beginInfo);

	return commandBuffer;
}

static void MGVK_ExecuteAndFreeCommandBuffer(MGG_GraphicsDevice* device, VkCommandBuffer commandBuffer, VkCommandPool pool)
{
	vkEndCommandBuffer(commandBuffer);

	VkFence renderFence;
	{
		VkFenceCreateInfo fenceCreateInfo = {};
		fenceCreateInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
		fenceCreateInfo.flags = 0;
		vkCreateFence(device->device, &fenceCreateInfo, nullptr, &renderFence);
		VK_SET_OBJECT_NAME(device->device, renderFence, VK_OBJECT_TYPE_FENCE, "MGVK_ExecuteAndFreeCommandBuffer.renderFence");
	}

	{
		std::lock_guard lock(device->queueMutex);

		VkSubmitInfo submitInfo = {};
		submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
		submitInfo.commandBufferCount = 1;
		submitInfo.pCommandBuffers = &commandBuffer;

		vkQueueSubmit(device->queue, 1, &submitInfo, renderFence);
	}

	vkWaitForFences(device->device, 1, &renderFence, VK_TRUE, UINT64_MAX);
	vkDestroyFence(device->device, renderFence, nullptr);

	pool = pool ? pool : device->cmdPool;
	vkFreeCommandBuffers(device->device, pool, 1, &commandBuffer);
}

MGG_GraphicsDevice* MGG_GraphicsDevice_Create(MGG_GraphicsSystem* system, MGG_GraphicsAdapter* adapter)
{
	assert(system != nullptr);
	assert(adapter != nullptr);

	auto device = new MGG_GraphicsDevice();

	device->instance = system->instance;
	device->physicalDevice = adapter->device;
	device->deviceFeatures = adapter->features;
	device->deviceProperties = adapter->properties;

	printf("Selected GPU: %s\n", device->deviceProperties.deviceName);
	printf("Supported Vulkan API version: %d.%d.%d\n", VK_API_VERSION_MAJOR(device->deviceProperties.apiVersion), VK_API_VERSION_MINOR(device->deviceProperties.apiVersion), VK_API_VERSION_PATCH(device->deviceProperties.apiVersion));

	// Capture some needed limits.
	device->minUniformBufferOffsetAlignment = adapter->properties.limits.minUniformBufferOffsetAlignment;

	uint32_t queueFamilyCount;
	vkGetPhysicalDeviceQueueFamilyProperties(device->physicalDevice, &queueFamilyCount, nullptr);
	assert(queueFamilyCount > 0);

	VkQueueFamilyProperties* queueFamilyProps = new VkQueueFamilyProperties[queueFamilyCount];
	device->graphicsQueueFamily = 0;
	{
		vkGetPhysicalDeviceQueueFamilyProperties(device->physicalDevice, &queueFamilyCount, queueFamilyProps);

		for (int i = 0; i < queueFamilyCount; i++)
		{
			if ((queueFamilyProps[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) != 0)
			{
				device->graphicsQueueFamily = i;
				break;
			}
		}

		delete [] queueFamilyProps;
	}

	VkDeviceQueueCreateInfo queueCreateInfo {};
	queueCreateInfo.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
	queueCreateInfo.queueFamilyIndex = device->graphicsQueueFamily;
	queueCreateInfo.queueCount = 1;
	float priority = 1.0f;
	queueCreateInfo.pQueuePriorities = &priority;

	// Check if VK_KHR_swapchain and VK_EXT_custom_border_color are supported
	std::vector<VkExtensionProperties> deviceExtensions;
	{
		uint32_t count;
		vkEnumerateDeviceExtensionProperties(device->physicalDevice, nullptr, &count, nullptr);
		deviceExtensions.resize(count);

		vkEnumerateDeviceExtensionProperties(device->physicalDevice, nullptr, &count, deviceExtensions.data());
	}

	bool swapChainSupported = false;
	bool scalarBlockLayoutSupported = false;
	bool hlslFunctionalitySupported = false;
	bool userTypeSupported = false;

	for (const auto& extension : deviceExtensions)
	{
		if (strcmp(extension.extensionName, VK_KHR_SWAPCHAIN_EXTENSION_NAME) == 0)
			swapChainSupported = true;
		if (strcmp(extension.extensionName, VK_EXT_SCALAR_BLOCK_LAYOUT_EXTENSION_NAME) == 0)
			scalarBlockLayoutSupported = true;
		if (strcmp(extension.extensionName, VK_EXT_CUSTOM_BORDER_COLOR_EXTENSION_NAME) == 0)
			device->customBorderColorSupported = system->supportsPhysicalDeviceProperties2EXT;
		if (strcmp(extension.extensionName, VK_GOOGLE_HLSL_FUNCTIONALITY1_EXTENSION_NAME) == 0)
			hlslFunctionalitySupported = true;
		if (strcmp(extension.extensionName, VK_GOOGLE_USER_TYPE_EXTENSION_NAME) == 0)
			userTypeSupported = true;
	}

	if (!swapChainSupported)
	{
		printf("%s is not supported by this driver!\n", VK_KHR_SWAPCHAIN_EXTENSION_NAME);
		// This is a critical failure.
		return nullptr;
	}

	// This is technically required by -fvk-use-dx-layout, but the driver may still accept it and it'll just work. It might also cause shader compilation failures, or insane rendering.
	// This has pretty good coverage.
	if (!scalarBlockLayoutSupported)
		printf("%s is not supported by this driver!\n", VK_EXT_SCALAR_BLOCK_LAYOUT_EXTENSION_NAME);
	if (!device->customBorderColorSupported) // We can live without this extention.
		printf("%s is not supported by this driver!\n", VK_EXT_CUSTOM_BORDER_COLOR_EXTENSION_NAME);
	// This is only required for reflection information when compiling shaders, so worst case it's just a validation failure. TODO: Potentially look at stripping this from the SPIR-V?
	if (!hlslFunctionalitySupported)
		printf("%s is not supported by this driver!\n", VK_GOOGLE_HLSL_FUNCTIONALITY1_EXTENSION_NAME);
	// This is the same as above - fine if it's not there.
	if (!userTypeSupported)
		printf("%s is not supported by this driver!\n", VK_GOOGLE_USER_TYPE_EXTENSION_NAME);

	std::vector<const char*> extensions;
	extensions.push_back(VK_KHR_SWAPCHAIN_EXTENSION_NAME);

	VkPhysicalDeviceFeatures enabledFeatures = {};
	if (device->deviceFeatures.sampleRateShading)
	{
		enabledFeatures.sampleRateShading = VK_TRUE;
	}
	if (device->deviceFeatures.occlusionQueryPrecise)
	{
		enabledFeatures.occlusionQueryPrecise = VK_TRUE;
	}
	if (device->deviceFeatures.samplerAnisotropy)
	{
		enabledFeatures.samplerAnisotropy = VK_TRUE;
	}

	VkDeviceCreateInfo deviceCreateInfo = { VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO };
	deviceCreateInfo.queueCreateInfoCount = 1;
	deviceCreateInfo.pQueueCreateInfos = &queueCreateInfo;
	deviceCreateInfo.pEnabledFeatures = &enabledFeatures;

	void* lastFeature = nullptr;

	VkPhysicalDeviceCustomBorderColorFeaturesEXT customBorderColorFeatures = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_CUSTOM_BORDER_COLOR_FEATURES_EXT };
	if (device->customBorderColorSupported)
	{
		VkPhysicalDeviceCustomBorderColorFeaturesEXT supportedCbc = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_CUSTOM_BORDER_COLOR_FEATURES_EXT };
		VkPhysicalDeviceFeatures2 supportedFeatures2 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2 };
		supportedFeatures2.pNext = &supportedCbc;
		vkGetPhysicalDeviceFeatures2(device->physicalDevice, &supportedFeatures2);

		extensions.push_back(VK_EXT_CUSTOM_BORDER_COLOR_EXTENSION_NAME);
		customBorderColorFeatures.customBorderColors = supportedCbc.customBorderColors;
		customBorderColorFeatures.customBorderColorWithoutFormat = supportedCbc.customBorderColorWithoutFormat;
		customBorderColorFeatures.pNext = lastFeature;
		lastFeature = &customBorderColorFeatures;
	}
	VkPhysicalDeviceScalarBlockLayoutFeatures scalarFeatures = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SCALAR_BLOCK_LAYOUT_FEATURES };
	if (scalarBlockLayoutSupported)
	{
		extensions.push_back(VK_EXT_SCALAR_BLOCK_LAYOUT_EXTENSION_NAME);
		scalarFeatures.scalarBlockLayout = VK_TRUE;
		scalarFeatures.pNext = lastFeature;
		lastFeature = &scalarFeatures;
	}
	if (hlslFunctionalitySupported)
		extensions.push_back(VK_GOOGLE_HLSL_FUNCTIONALITY1_EXTENSION_NAME);
	if (userTypeSupported)
		extensions.push_back(VK_GOOGLE_USER_TYPE_EXTENSION_NAME);

	VkPhysicalDeviceFeatures2 deviceFeatures2 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2 };
	if (lastFeature != nullptr)
	{
		deviceFeatures2.features = enabledFeatures;
		deviceFeatures2.pNext = lastFeature;

		deviceCreateInfo.pEnabledFeatures = nullptr;
		deviceCreateInfo.pNext = &deviceFeatures2;
	}

	// Enable device extensions requested by the game.
	const char* requestedDeviceExtensionsSetting = MGC_Config_GetString(MGPlatformConfigKey::VulkanDeviceExtensions);
	std::vector<std::string> requestedDeviceExtensions;
	if (requestedDeviceExtensionsSetting != nullptr && requestedDeviceExtensionsSetting[0] != '\0')
	{
		std::stringstream ss(requestedDeviceExtensionsSetting);
		std::string ext;

		while (ss >> ext)
		{
			requestedDeviceExtensions.push_back(ext);
		}

		for (const auto& extensionString : requestedDeviceExtensions)
		{
			bool found = false;
			for (auto existingExtension : extensions)
			{
				if (strcmp(existingExtension, extensionString.c_str()) == 0)
				{
					found = true;
					break;
				}
			}
			if (!found)
			{
				extensions.push_back(extensionString.c_str());
			}
		}
	}

	deviceCreateInfo.enabledExtensionCount = extensions.size();
	deviceCreateInfo.ppEnabledExtensionNames = extensions.data();

	auto res = vkCreateDevice(device->physicalDevice, &deviceCreateInfo, NULL, &device->device);
	VK_CHECK_RESULT(res);
	VK_SET_OBJECT_NAME(device->device, device->device, VK_OBJECT_TYPE_DEVICE, "MGG_GraphicsDevice.device");
	VK_SET_OBJECT_NAME(device->device, device->physicalDevice, VK_OBJECT_TYPE_PHYSICAL_DEVICE, "MGG_GraphicsDevice.physicalDevice");

	VmaAllocatorCreateInfo allocatorInfo = {};
	allocatorInfo.instance = system->instance;
	allocatorInfo.physicalDevice = device->physicalDevice;
	allocatorInfo.device = device->device;
	vmaCreateAllocator(&allocatorInfo, &device->allocator);

	vkGetDeviceQueue(device->device, device->graphicsQueueFamily, 0, &device->queue);

	VkCommandPoolCreateInfo cmdPoolInfo = { VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO };
	cmdPoolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
	cmdPoolInfo.queueFamilyIndex = device->graphicsQueueFamily;
	res = vkCreateCommandPool(device->device, &cmdPoolInfo, nullptr, &device->cmdPool);
	VK_CHECK_RESULT(res);
	VK_SET_OBJECT_NAME(device->device, device->cmdPool, VK_OBJECT_TYPE_COMMAND_POOL, "MGG_GraphicsDevice.cmdPool");

	// Create the command pool for graphics transfers.
	res = vkCreateCommandPool(device->device, &cmdPoolInfo, nullptr, &device->transferPool);
	VK_CHECK_RESULT(res);
	VK_SET_OBJECT_NAME(device->device, device->transferPool, VK_OBJECT_TYPE_COMMAND_POOL, "MGG_GraphicsDevice.transferPool");

	// Create the pipeline cache which is used at runtime
	// to speed up pipeline creation.
	VkPipelineCacheCreateInfo pipelineCache{ VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO };
	pipelineCache.pNext = NULL;
	pipelineCache.initialDataSize = 0;
	pipelineCache.pInitialData = NULL;
	pipelineCache.flags = 0;
	res = vkCreatePipelineCache(device->device, &pipelineCache, nullptr, &device->pipelineCache);
	VK_CHECK_RESULT(res);
	VK_SET_OBJECT_NAME(device->device, device->pipelineCache, VK_OBJECT_TYPE_PIPELINE_CACHE, "MGG_GraphicsDevice.pipelineCache");

	// Initialize all the device state.
	device->scissorDirty = true;
	device->uniformsDirty = 0xFFFFFFFF;
	device->textureSamplerDirty = 0xFFFFFFFF;
	device->vertexBuffersDirty = 0xFFFFFFFF;
	device->pipelineStateDirty = true;
	device->currentTextureId = 1;
	device->currentSamplerId = 1;
	device->blendFactorDirty = true;
	device->renderTargetDirty = true;
	device->inRenderPass = false;
	device->blendFactor[0] = device->blendFactor[1] = device->blendFactor[2] = device->blendFactor[3] = 1;
	memset(device->descriptorSets, 0, sizeof(device->descriptorSets));
	memset(device->dynamicOffsets, 0, sizeof(device->dynamicOffsets));
	memset(device->vertexBuffers, 0, sizeof(device->vertexBuffers));
	memset(device->vertexOffsets, 0, sizeof(device->vertexOffsets));
	memset(device->uniforms, 0, sizeof(device->uniforms));
	memset(device->textures, 0, sizeof(device->textures));
	memset(device->samplers, 0, sizeof(device->samplers));
	memset(&device->pipelineState, 0, sizeof(device->pipelineState));

	// Setup default "null" textures for each type.
	{
		auto tex = MGG_Texture_Create(device, MGTextureType::_2D, MGSurfaceFormat::Color, 2, 2, 1, 1, 1);
		uint32_t black[] = {0,0,0,0};
		MGG_Texture_SetData(device, tex, 0, 0, 0, 0, 0, 0, 0, 0, (mgbyte*)black, sizeof(black));
		device->nullTexture[(int)MGTextureType::_2D] = tex;
	}
	{
		auto tex = MGG_Texture_Create(device, MGTextureType::_3D, MGSurfaceFormat::Color, 2, 2, 2, 1, 1);
		uint32_t black[] = {0,0,0,0,0,0,0,0};
		MGG_Texture_SetData(device, tex, 0, 0, 0, 0, 0, 0, 0, 0, (mgbyte*)black, sizeof(black));
		device->nullTexture[(int)MGTextureType::_3D] = tex;
	}
	{
		auto tex = MGG_Texture_Create(device, MGTextureType::Cube, MGSurfaceFormat::Color, 2, 2, 1, 1, 6);
		uint32_t black[] = {0,0,0,0};
		MGG_Texture_SetData(device, tex, 0, 0, 0, 0, 0, 0, 0, 0, (mgbyte*)black, sizeof(black));
		MGG_Texture_SetData(device, tex, 0, 1, 0, 0, 0, 0, 0, 0, (mgbyte*)black, sizeof(black));
		MGG_Texture_SetData(device, tex, 0, 2, 0, 0, 0, 0, 0, 0, (mgbyte*)black, sizeof(black));
		MGG_Texture_SetData(device, tex, 0, 3, 0, 0, 0, 0, 0, 0, (mgbyte*)black, sizeof(black));
		MGG_Texture_SetData(device, tex, 0, 4, 0, 0, 0, 0, 0, 0, (mgbyte*)black, sizeof(black));
		MGG_Texture_SetData(device, tex, 0, 5, 0, 0, 0, 0, 0, 0, (mgbyte*)black, sizeof(black));
		device->nullTexture[(int)MGTextureType::Cube] = tex;
	}

	return device;
}

static void MGVK_CleanupSwapChain(MGG_GraphicsDevice* device)
{
	{
		std::lock_guard lock(device->queueMutex);
		vkQueueWaitIdle(device->queue);
	}

	// Destroy all the frame resources.
	device->pipelineState.targets = nullptr;
	device->inRenderPass = false;

	// Clear any bound swapchain target pointer before destroying textures.
	if (device->targets.targets[0] != nullptr && device->targets.targets[0]->isSwapchain)
	{
		device->targets.targets[0] = nullptr;
		device->targets.numTargets = 0;
		device->pipelineStateDirty = true;
		device->renderTargetDirty = true;
	}

	// Destroy framebuffers and render passes that are dependent on the swapchain.
	// We iterate this way because we are removing elements from the map.
	auto& cache = device->targetCache;
	for (auto itr = cache.begin(); itr != cache.end();)
	{
		bool usesSwapchain = false;
		auto targetSetCache = itr->second;

		// Check if any of the targets in this cache entry are part of the swapchain.
		for (int i = 0; i < targetSetCache->set.numTargets; ++i)
		{
			if (targetSetCache->set.targets[i] && targetSetCache->set.targets[i]->isSwapchain)
			{
				usesSwapchain = true;
				break;
			}
		}

		if (usesSwapchain)
		{
			// Clean up any pipelines that point at this target set cache.
			MGVK_DestroyPipelines(device, [targetSetCache](const MGVK_PipelineState& s)
				{
					return s.targets == targetSetCache;
				});

			// This cache entry uses the swapchain, so it's safe to destroy.
			for (int i = 0; i < MGVK_NUM_TARGETS; ++i)
			{
				auto& view = targetSetCache->arraySlicesViews[i];
				if (view.has_value()) {
					vkDestroyImageView(device->device, view.value(), nullptr);
				}
			}
			vkDestroyRenderPass(device->device, targetSetCache->renderPass, nullptr);
			vkDestroyFramebuffer(device->device, targetSetCache->framebuffer, nullptr);
			delete targetSetCache;

			// Erase the element and get an iterator to the next one.
			itr = cache.erase(itr);
		}
		else
		{
			// This is an off-screen render target, so leave it alone and
			// move to the next element.
			++itr;
		}
	}

	if (device->swapchain != VK_NULL_HANDLE)
	{
		vkDestroySwapchainKHR(device->device, device->swapchain, nullptr);
		device->swapchain = VK_NULL_HANDLE;
	}

	// Cleanup the swap chain images.
	for (size_t i = 0; i < device->swapchainCount; i++)
	{
		auto& swap = device->swapchains[i];
		auto chain = swap.texture;
		swap.texture = nullptr;

		if (chain == nullptr)
			continue;

		// Note the image is freed by vkDestroySwapchainKHR.
		vkDestroyImageView(device->device, chain->target_view, nullptr);
		vmaFreeMemory(device->allocator, chain->allocation);

		// Cleanup MSAA resolve image.
		if (chain->msImage != nullptr)
		{
			vkDestroyImageView(device->device, chain->resolve_view, nullptr);
			vmaDestroyImage(device->allocator, chain->msImage, chain->msAllocation);
		}

		if (chain->depthTexture != nullptr)
		{
			vkDestroyImageView(device->device, chain->depthTexture->target_view, nullptr);
			vmaDestroyImage(device->allocator, chain->depthTexture->image, chain->depthTexture->allocation);
			delete chain->depthTexture;
		}

		delete chain;
	}
}

void MGG_GraphicsDevice_Destroy(MGG_GraphicsDevice* device)
{
	assert(device != nullptr);

	// Be sure we're done drawing.
	// Prevents some exceptions while shutting down.
	vkDeviceWaitIdle(device->device);

	MGVK_WaitPendingTransfers(device, nullptr);

	MGVK_CleanupPendingTransfers(device);

	MGVK_CleanupSwapChain(device);

	for (auto pair : device->shader_programs)
	{
		vkDestroyPipelineLayout(device->device, pair.second->layout, nullptr);
		delete pair.second;
	}
	device->shader_programs.clear();

	vkDestroyPipelineCache(device->device, device->pipelineCache, nullptr);

	while (device->all_buffers.size() > 0)
		MGG_Buffer_Destroy(device, device->all_buffers[0]);

	for (size_t i = 0; i < device->swapchainCount; i++)
	{
		auto& frame = device->frames[i];

		vkDestroySemaphore(device->device, frame.imageAcquiredSemaphore, nullptr);
		vkDestroyFence(device->device, frame.completedFence, nullptr);
		vkFreeCommandBuffers(device->device, device->cmdPool, 1, &frame.commandBuffer);
	}

	for (size_t i = 0; i < device->swapchainCount; i++)
	{
		auto& swap = device->swapchains[i];
		vkDestroySemaphore(device->device, swap.renderCompleteSemaphore, nullptr);
	}

	vkDestroyCommandPool(device->device, device->transferPool, nullptr);
	vkDestroyCommandPool(device->device, device->cmdPool, nullptr);

	for (int i=0; i < 3; i++)
		MGG_Texture_Destroy(device, device->nullTexture[i]);

	for (size_t i = 0; i < device->swapchainCount; i++)
		MGVK_DestroyFrameResources(device, i, true);

	if (device->surface != nullptr)
		vkDestroySurfaceKHR(device->instance, device->surface, nullptr);

	vmaDestroyAllocator(device->allocator);

	vkDestroyDevice(device->device, nullptr);

	delete device;
}

void MGG_GraphicsDevice_GetCaps(MGG_GraphicsDevice* device, MGG_GraphicsDevice_Caps& caps)
{
	assert(device != nullptr);

	// TODO: Get actual stats from the device!

	caps.MaxTextureSlots = 16;
	caps.MaxVertexBufferSlots = 8;
	caps.MaxVertexTextureSlots = 8;

	// TODO: The following values match what were hard coded on the managed
	// 		 side in GraphicsCapabilities.Native.cs
	//
	//		 Need to update the hard code values to get the actual caps
	//		 from the device itself.
	caps.MaxTextureAnisotropy = 16;
	caps.SupportsNonPowerOfTwo = true;
	caps.SupportsTextureFilterAnisotropic = true;
	caps.MaxMultiSampleCount = 4;
	caps.SupportsDepth24 = true;
	caps.SupportsPackedDepthStencil = true;
	caps.SupportsDepthNonLinear = false;
	caps.SupportsTextureMaxLevel = true;
	caps.SupportsDxt1 = true;
	caps.SupportsS3tc = true;
	caps.SupportsSRgb = true;
	caps.SupportsDepthClamp = true;
	caps.SupportsTextureArrays = true;
	caps.SupportsVertexTextures = true;
	caps.SupportsFloatTextures = true;
	caps.SupportsHalfFloatTextures = true;
	caps.SupportsNormalized = true;
	caps.SupportsInstancing = true;
	caps.SupportsBaseIndexInstancing = true;
	caps.SupportsSeparateBlendStates = true;

	// Vulkan shader profile from pipeline.
	caps.ShaderProfile = 80;
}

mgint MGG_GraphicsDevice_GetBackBufferMultiSampleCount(MGG_GraphicsDevice* device)
{
	assert(device != nullptr);
	return device->multiSampleCount;
}

void MGVK_RecreateSwapChain(
	MGG_GraphicsDevice* device,
	void* nativeWindowHandle,
	mguint width,
	mguint height,
	VkFormat vkColor,
	VkFormat vkDepth,
	mgint multiSampleCount,
	mgint syncInterval)
{
	assert(device != nullptr);
	assert(nativeWindowHandle != nullptr);

	vkDeviceWaitIdle(device->device);

	std::lock_guard lock(device->queueMutex);

	VkResult res;

	// Create the surface.
#if defined(MG_SDL2)
	auto sdl_window = (SDL_Window*)nativeWindowHandle;
	if (sdl_window != device->window)
	{
		MGVK_CleanupSwapChain(device);

		if (device->surface != nullptr)
			vkDestroySurfaceKHR(device->instance, device->surface, nullptr);

		if (!SDL_Vulkan_CreateSurface(sdl_window, device->instance, &device->surface))
		{
			printf("SDL_Vulkan_CreateSurface failed: %s\n", SDL_GetError());
			fflush(stdout);

			device->surface = VK_NULL_HANDLE;
			return;
		}
		VK_SET_OBJECT_NAME(device->device, (uint64_t)device->surface, VK_OBJECT_TYPE_SURFACE_KHR, "MGG_GraphicsDevice.surface");

		device->window = sdl_window;
	}
#else
#error Not Implemented
#endif

	MGVK_CleanupSwapChain(device);

	VkSurfaceCapabilitiesKHR surface_capabilities;
	res = vkGetPhysicalDeviceSurfaceCapabilitiesKHR(device->physicalDevice, device->surface, &surface_capabilities);
	VK_CHECK_RESULT(res);

	// If max extent is zero'd, it means the window is minimized, and we should leave the swapchain to VK_NULL_HANDLE and stop rendering (this is done in MGP_Platform_BeforeDraw()).
	if (surface_capabilities.maxImageExtent.width == 0 || surface_capabilities.maxImageExtent.height == 0)
		return;

#ifdef DEBUG
	printf("RecreateSwapchain: req=%d,%d, cur=%d,%d, min=%d,%d, max=%d,%d\n",
		width, height,
		surface_capabilities.currentExtent.width, surface_capabilities.currentExtent.height,
		surface_capabilities.minImageExtent.width, surface_capabilities.minImageExtent.height,
		surface_capabilities.maxImageExtent.width, surface_capabilities.maxImageExtent.height);
#endif

	// Clamp the multisample count to the max supported.
	{
		mgint maxMultisampleCount = 1;
		VkSampleCountFlags counts = device->deviceProperties.limits.framebufferColorSampleCounts;
		if ((counts & VK_SAMPLE_COUNT_64_BIT) != 0)
			maxMultisampleCount = 64;
		else if ((counts & VK_SAMPLE_COUNT_32_BIT) != 0)
			maxMultisampleCount = 32;
		else if ((counts & VK_SAMPLE_COUNT_16_BIT) != 0)
			maxMultisampleCount = 16;
		else if ((counts & VK_SAMPLE_COUNT_8_BIT) != 0)
			maxMultisampleCount = 8;
		else if ((counts & VK_SAMPLE_COUNT_4_BIT) != 0)
			maxMultisampleCount = 4;
		else if ((counts & VK_SAMPLE_COUNT_2_BIT) != 0)
			maxMultisampleCount = 2;

		multiSampleCount = std::clamp(multiSampleCount, 1, maxMultisampleCount);
	}

	// We store the requested/intended size as canonical swapchain dimensions on the device.
	device->swapchainWidth = width;
	device->swapchainHeight = height;

	// Clamp for actual swapchain creation.
	// We apply the extent range to the entire swapchain size to avoid surface scaling and errors.
	uint32_t clampedWidth = std::clamp(width, surface_capabilities.minImageExtent.width, surface_capabilities.maxImageExtent.width);
	uint32_t clampedHeight = std::clamp(height, surface_capabilities.minImageExtent.height, surface_capabilities.maxImageExtent.height);
	device->colorFormat = vkColor;
	device->depthFormat = vkDepth;
	device->multiSampleCount = multiSampleCount;

	// Check if the requested color format is supported, and fallback to another one otherwise.
	VkFormat surface_format = VK_FORMAT_UNDEFINED;
	{
		uint32_t format_count = 0;
		res = vkGetPhysicalDeviceSurfaceFormatsKHR(device->physicalDevice, device->surface, &format_count, nullptr);
		VK_CHECK_RESULT(res);

		std::vector<VkSurfaceFormatKHR> surfFormats(format_count);
		res = vkGetPhysicalDeviceSurfaceFormatsKHR(device->physicalDevice, device->surface, &format_count, surfFormats.data());
		VK_CHECK_RESULT(res);

	RETRY_SURFACE_FORMAT_SEARCH:

		for (const auto& surfFormat : surfFormats)
		{
			if (surfFormat.colorSpace != VK_COLOR_SPACE_SRGB_NONLINEAR_KHR)
				continue;
			if (surfFormat.format != vkColor)
				continue;

			// The expected format is supported.
			surface_format = surfFormat.format;
			break;
		}

		// Some hardware only supports BGRA.
		// For the swapchain allow BGRA to match to RGBA.
		if (surface_format == VK_FORMAT_UNDEFINED && vkColor == VK_FORMAT_R8G8B8A8_UNORM)
		{
			vkColor = VK_FORMAT_B8G8R8A8_UNORM;
			goto RETRY_SURFACE_FORMAT_SEARCH;
		}

		if (surface_format == VK_FORMAT_UNDEFINED && vkColor == VK_FORMAT_R8G8B8A8_SRGB)
		{
			vkColor = VK_FORMAT_B8G8R8A8_SRGB;
			goto RETRY_SURFACE_FORMAT_SEARCH;
		}

		if (surface_format == VK_FORMAT_UNDEFINED)
		{
			// TODO: We need a better "log" method that isn't just printfs.
			// TODO: Would be nice to log the unsupported surface format.

			printf("Requested swapchain format was unsupported!\n");
			return;
		}
	}

	// Requested swapchain extent will be clamped based on the surface's min/max extent.
	// In most cases these will match the current extent, as specified at window/surface creation time.
	VkExtent2D extent;
	extent.width = clampedWidth;
	extent.height = clampedHeight;

	/*
	VkSwapchainPresentScalingCreateInfoEXT scalingCreateInfo = {};
	scalingCreateInfo.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_PRESENT_SCALING_CREATE_INFO_EXT;
	scalingCreateInfo.scalingBehavior = VK_PRESENT_SCALING_ASPECT_RATIO_STRETCH_BIT_EXT | VK_PRESENT_SCALING_STRETCH_BIT_EXT;
	scalingCreateInfo.presentGravityX = VK_PRESENT_GRAVITY_CENTERED_BIT_EXT;
	scalingCreateInfo.presentGravityY = VK_PRESENT_GRAVITY_CENTERED_BIT_EXT;
	*/

	// Query supported present modes and select the best one
	uint32_t presentModeCount = 0;
	res = vkGetPhysicalDeviceSurfacePresentModesKHR(device->physicalDevice, device->surface, &presentModeCount, nullptr);
	VK_CHECK_RESULT(res);

	std::vector<VkPresentModeKHR> presentModes(presentModeCount);
	res = vkGetPhysicalDeviceSurfacePresentModesKHR(device->physicalDevice, device->surface, &presentModeCount, presentModes.data());
	VK_CHECK_RESULT(res);

	// Prefer MAILBOX -> IMMEDIATE -> FIFO (FIFO is always supported)
	device->syncInterval = syncInterval; // 0 is IMMEDIATE, 1 is either MAILBOX or FIFO, 2 is half-Vsync and we currently don't support that on Vulkan.
	VkPresentModeKHR selectedPresentMode = VK_PRESENT_MODE_FIFO_KHR; // Default, guaranteed to be supported by Vulkan specs.
	for (const auto& presentMode : presentModes)
	{
		// We used to upgrade FIFO to MAILBOX when supported because it should be preferred,
		// but driver support seems to be broken sometimes. Some drivers report MAILBOX
		// as supported but will actually behave like IMMEDIATE instead.
		/*
		if (device->syncInterval > 0 &&
			presentModes[i] == VK_PRESENT_MODE_MAILBOX_KHR)
		{
			selectedPresentMode = VK_PRESENT_MODE_MAILBOX_KHR;
			fprintf(stderr, "Vsync is upgraded.\n");
			break;
		}
		*/
		// Vsync is disabled, set IMMEDIATE if supported
		if (device->syncInterval == 0 &&
			presentMode == VK_PRESENT_MODE_IMMEDIATE_KHR)
		{
			selectedPresentMode = VK_PRESENT_MODE_IMMEDIATE_KHR;
			break;
		}
	}

	VkSwapchainCreateInfoKHR create_info = { VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR };
	create_info.surface = device->surface;
	create_info.imageFormat = surface_format;
	create_info.imageColorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
	create_info.imageExtent = extent;
	create_info.imageArrayLayers = 1;
	create_info.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
	create_info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
	create_info.preTransform = surface_capabilities.currentTransform;
	create_info.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
	create_info.presentMode = selectedPresentMode;
	create_info.clipped = VK_TRUE;
	//create_info.pNext = &scalingCreateInfo;

	// This seems to just be a suggestion to vkCreateSwapchainKHR and
	// vkGetSwapchainImagesKHR will really define the final number.
	create_info.minImageCount = std::max(2u, surface_capabilities.minImageCount);
	if (surface_capabilities.maxImageCount > 0)
		create_info.minImageCount = std::min(create_info.minImageCount, surface_capabilities.maxImageCount);

	res = vkCreateSwapchainKHR(device->device, &create_info, nullptr, &device->swapchain);
	VK_CHECK_RESULT(res);
	VK_SET_OBJECT_NAME(device->device, device->swapchain, VK_OBJECT_TYPE_SWAPCHAIN_KHR, "MGG_GraphicsDevice.swapchain");

	device->actualSwapchainWidth = clampedWidth;
	device->actualSwapchainHeight = clampedHeight;

	uint32_t swapchainCount = 0;
	res = vkGetSwapchainImagesKHR(device->device, device->swapchain, &swapchainCount, NULL);
	VK_CHECK_RESULT(res);

	// Do we need to change the number of swapchain images?  This can happen for various reasons
	// including display changes and refresh rates.
	if (swapchainCount != device->swapchainCount)
	{
		// Free any existing swapchain frame info and recreate it.
		if (device->swapchains.size() > 0)
		{
			for (size_t i = 0; i < device->swapchainCount; i++)
			{
				// TODO: Should we wait for fences here or is vkDeviceWaitIdle enough?

				auto& frame = device->frames[i];
				vkDestroySemaphore(device->device, frame.imageAcquiredSemaphore, nullptr);
				vkDestroyFence(device->device, frame.completedFence, nullptr);
				if (frame.uniforms)
					MGG_Buffer_Destroy(device, frame.uniforms);
				MGVK_DestroyFrameResources(device, i, true);

				auto& swap = device->swapchains[i];
				vkDestroySemaphore(device->device, swap.renderCompleteSemaphore, nullptr);
			}

			device->frames.clear();
			device->swapchains.clear();
		}

		// Since we know that all rendering has stopped it is
		// safe to free all the descriptors and let them recreate
		// on the next draw.  This removes all flicker caused by
		// bad descriptor caches.
		MGVK_ProcessDescriptorCaches(device, 0);

		device->swapchainCount = swapchainCount;
		device->frameIndex = device->frame % device->swapchainCount;
		device->freeFrames = device->swapchainCount + 1;

		VkCommandBufferAllocateInfo comBufferInfo =
		{
			VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
			NULL,
			device->cmdPool,
			VK_COMMAND_BUFFER_LEVEL_PRIMARY,
			1
		};

		device->frames.resize(swapchainCount);
		device->swapchains.resize(swapchainCount);

		for (int i = 0; i < device->swapchainCount; i++)
		{
			auto& frame = device->frames[i];

			res = vkAllocateCommandBuffers(device->device, &comBufferInfo, &frame.commandBuffer);
			VK_CHECK_RESULT(res);
			VK_SET_OBJECT_NAME(device->device, frame.commandBuffer, VK_OBJECT_TYPE_COMMAND_BUFFER, "MGVK_Frame.buffer[%d]", i);

			VkSemaphoreCreateInfo semaphore_create_info = { VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };
			res = vkCreateSemaphore(device->device, &semaphore_create_info, NULL, &frame.imageAcquiredSemaphore);
			VK_CHECK_RESULT(res);
			VK_SET_OBJECT_NAME(device->device, frame.imageAcquiredSemaphore, VK_OBJECT_TYPE_SEMAPHORE, "MGVK_Frame.imageAcquiredSemaphore");

			VkFenceCreateInfo fence_create_info = { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
			fence_create_info.flags = 0;//VK_FENCE_CREATE_SIGNALED_BIT;
			res = vkCreateFence(device->device, &fence_create_info, NULL, &frame.completedFence);
			VK_CHECK_RESULT(res);
			VK_SET_OBJECT_NAME(device->device, frame.completedFence, VK_OBJECT_TYPE_FENCE, "MGVK_Frame.completedFence[%d]", i);

			auto& swap = device->swapchains[i];
			res = vkCreateSemaphore(device->device, &semaphore_create_info, NULL, &swap.renderCompleteSemaphore);
			VK_CHECK_RESULT(res);
		}
	}

	std::vector<VkImage> swapchainImages(swapchainCount);
	res = vkGetSwapchainImagesKHR(device->device, device->swapchain, &swapchainCount, swapchainImages.data());
	VK_CHECK_RESULT(res);

	for (uint32_t i = 0; i < swapchainCount; ++i)
	{
		MGG_Texture* texture = new MGG_Texture;
		memset(texture, 0, sizeof(MGG_Texture));

		texture->writeFrame = -1;

		VkImageCreateInfo image_create_info = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
		image_create_info.imageType = VK_IMAGE_TYPE_2D;
		image_create_info.format = surface_format;
		image_create_info.extent = { clampedWidth, clampedHeight, 1 };
		image_create_info.mipLevels = 1;
		image_create_info.arrayLayers = 1;
		image_create_info.samples = VK_SAMPLE_COUNT_1_BIT;
		image_create_info.tiling = VK_IMAGE_TILING_OPTIMAL;
		image_create_info.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
		image_create_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
		image_create_info.initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

		texture->info = image_create_info;
		texture->image = swapchainImages[i];
		texture->isSwapchain = texture->isTarget = true;
		texture->multiSampleCount = multiSampleCount;
		VK_SET_OBJECT_NAME(device->device, texture->image, VK_OBJECT_TYPE_IMAGE, "MGG_Texture.image (Swapchain %d)", i);

		if (multiSampleCount > 1)
		{
			image_create_info.samples = ToVkSampleCount(multiSampleCount);
			image_create_info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

			VmaAllocationCreateInfo allocInfo = {};
			allocInfo.usage = VMA_MEMORY_USAGE_GPU_ONLY;
			VkResult res = vmaCreateImage(device->allocator, &image_create_info, &allocInfo, &texture->msImage, &texture->msAllocation, nullptr);
			VK_CHECK_RESULT(res);
			VK_SET_OBJECT_NAME(device->device, texture->msImage, VK_OBJECT_TYPE_IMAGE, "MGG_Texture.msImage (Swapchain %d)", i);

			{
				VkImageViewCreateInfo image_view_create_info = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
				image_view_create_info.image = texture->image;
				image_view_create_info.viewType = ToVkImageViewType(texture->type);
				image_view_create_info.format = texture->info.format;
				image_view_create_info.subresourceRange.aspectMask = DetermineAspectMask(texture->info.format);
				image_view_create_info.subresourceRange.baseMipLevel = 0;
				image_view_create_info.subresourceRange.levelCount = 1;
				image_view_create_info.subresourceRange.baseArrayLayer = 0;
				image_view_create_info.subresourceRange.layerCount = texture->info.arrayLayers;

				VkResult res = vkCreateImageView(device->device, &image_view_create_info, NULL, &texture->resolve_view);
				VK_CHECK_RESULT(res);
			}
		}

		texture->target_view = CreateImageView(device, texture, image_create_info.mipLevels);
		VK_SET_OBJECT_NAME(device->device, texture->target_view, VK_OBJECT_TYPE_IMAGE_VIEW, "MGG_Texture.target_view (Swapchain %d)", i);

		if (device->depthFormat != VK_FORMAT_UNDEFINED)
		{
            texture->depthTexture = CreateDepthTexture(device, device->depthFormat, texture->info.extent.width, texture->info.extent.height, texture->multiSampleCount);
			VK_SET_OBJECT_NAME(device->device, texture->depthTexture->image, VK_OBJECT_TYPE_IMAGE, "MGG_Texture.depthTexture.image (Swapchain %d)", i);
			texture->depthTexture->target_view = CreateImageView(device, texture->depthTexture, 1);
			VK_SET_OBJECT_NAME(device->device, texture->depthTexture->target_view, VK_OBJECT_TYPE_IMAGE_VIEW, "MGG_Texture.depthTexture.target_view (Swapchain %d)", i);
		}

		texture->layouts[0] = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
		device->swapchains[i].texture = texture;
	}


	for (int i = 0; i < device->swapchainCount; i++)
	{
		auto& frame = device->frames[i];
		frame.image_index = -1;
		vkDestroySemaphore(device->device, frame.imageAcquiredSemaphore, nullptr);
		VkSemaphoreCreateInfo semaphore_create_info = { VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };
		res = vkCreateSemaphore(device->device, &semaphore_create_info, NULL, &frame.imageAcquiredSemaphore);
		VK_CHECK_RESULT(res);
		VK_SET_OBJECT_NAME(device->device, frame.imageAcquiredSemaphore, VK_OBJECT_TYPE_SEMAPHORE, "MGVK_Frame.imageAcquiredSemaphore");
	}
}

void MGVK_RecreateSwapChain(MGG_GraphicsDevice* device)
{
	MGVK_CleanupSwapChain(device);

	if (device->window == nullptr)
	{
		printf("Cannot recreate swapchain: window is null!\n");
		fflush(stdout);

		return;
	}

#ifdef MG_SDL2
	// Ensure any pending resize is flushed in the SDL event queue.
	SDL_PumpEvents();
#endif

	// Preserve the developer's intended backbuffer dimensions.
	MGVK_RecreateSwapChain(
		device,
		device->window,
		device->swapchainWidth,
		device->swapchainHeight,
		device->colorFormat,
		device->depthFormat,
		device->multiSampleCount,
		device->syncInterval);
}

mgbyte MGG_GraphicsDevice_ResizeSwapchain(
	MGG_GraphicsDevice* device,
	void* nativeWindowHandle,
	mgint width,
	mgint height,
	MGSurfaceFormat color,
	MGDepthFormat depth,
	mgint multiSampleCount,
	mgint syncInterval)
{
	assert(device);

	// There is no zero... always at least 1.
	if (multiSampleCount == 0)
		multiSampleCount = 1;

	auto vkColor = ToVkFormat(color);
	auto vkDepth = ToVkFormat(depth);

	// Skip recreation if nothing of importance has actually changed.
	if (device->swapchain != VK_NULL_HANDLE &&
		device->actualSwapchainWidth == static_cast<uint32_t>(width) &&
		device->actualSwapchainHeight == static_cast<uint32_t>(height) &&
		device->colorFormat == vkColor &&
		device->depthFormat == vkDepth &&
		device->syncInterval == syncInterval &&
		device->multiSampleCount == multiSampleCount)
	{
		device->swapchainWidth = static_cast<uint32_t>(width);
		device->swapchainHeight = static_cast<uint32_t>(height);

		return 1;
	}

	bool isSwapchainBound = device->targets.targets[0] != nullptr &&
		device->targets.targets[0]->isSwapchain;

	MGVK_RecreateSwapChain(device, nativeWindowHandle, width, height, vkColor, vkDepth, multiSampleCount, syncInterval);

	MGVK_PrepareFrame(device);

	if (isSwapchainBound)
	{
		MGG_GraphicsDevice_SetRenderTargets(device, nullptr, nullptr, 0);
	}

	return 1;
}


static void MGVK_ProcessDescriptorCaches(MGG_GraphicsDevice* device, FrameCounter currentFrame)
{
	// Here we go thru the shaders and move any
	// descriptors that haven't been used in a few
	// frames to the correct free list.

	// TODO: This could be a ton of iteration.
	// Maybe keep a list of recently used shaders
	// or descriptors and only process those?

	auto shader = device->all_shaders.begin();
	for (; shader != device->all_shaders.end(); shader++)
	{
		auto& usedSets = (*shader)->usedSets;
		auto& freeSets = (*shader)->freeSets;

		auto pair = usedSets.begin();
		for (; pair != usedSets.end();)
		{
			auto diff = currentFrame - pair->second->frame;
			if (diff < device->freeFrames)
			{
				pair++;
				continue;
			}

			freeSets.push(pair->second);
			pair = usedSets.erase(pair);
		}
	}
}

void MGVK_BeginCommandBuffer(VkCommandBuffer commandBuffer)
{
	VkCommandBufferBeginInfo beginInfo =
	{
		VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
		NULL,
		VK_COMMAND_BUFFER_USAGE_SIMULTANEOUS_USE_BIT,
		NULL
	};

	auto res = vkResetCommandBuffer(commandBuffer, VK_COMMAND_BUFFER_RESET_RELEASE_RESOURCES_BIT);
	VK_CHECK_RESULT(res);
	res = vkBeginCommandBuffer(commandBuffer, &beginInfo);
	VK_CHECK_RESULT(res);

	//vkCmdSetDepthClampEnableEXT(commandBuffer, VK_TRUE);
}

static void MGVK_TryAcquireSwap(MGG_GraphicsDevice* device)
{
	VkResult res;

	for (int attempt = 0; attempt < 2; ++attempt)
	{
		auto& frame = device->frames[device->frameIndex];

		// Block and wait for the frame to be done rendering.
		if (frame.is_rendering)
		{
			res = vkWaitForFences(device->device, 1, &frame.completedFence, VK_TRUE, UINT64_MAX);
			VK_CHECK_RESULT(res);
			frame.is_rendering = false;
		}

		// Do we need to get the next swapchain image?
		if (device->swapchain == VK_NULL_HANDLE || frame.image_index != -1)
		{
			break;
		}

		res = vkAcquireNextImageKHR(
			device->device,
			device->swapchain,
			UINT64_MAX,
			frame.imageAcquiredSemaphore,
			VK_NULL_HANDLE,
			&frame.image_index);

		if (res == VK_ERROR_OUT_OF_DATE_KHR)
		{
			frame.image_index = -1;
			if (attempt == 0)
			{
				MGVK_RecreateSwapChain(device);
				continue;
			}
			break;
		}

		if (res != VK_SUBOPTIMAL_KHR)
		{
			VK_CHECK_RESULT(res);
		}

		break;
	}

	auto& frame = device->frames[device->frameIndex];
	res = vkResetFences(device->device, 1, &frame.completedFence);
	VK_CHECK_RESULT(res);
}

void MGVK_PrepareFrame(MGG_GraphicsDevice* device)
{
	// This is only here for the first frame or for after the
	// swapchain is resized...  normally this occurs on Present.
	// Note: Since this may recreate the swapchain and reallocate device->frames,
	// it needs to run before obtaining a reference to the current frame.
	MGVK_TryAcquireSwap(device);

	auto& frame = device->frames[device->frameIndex];

	// Cleanup resources from the last time this frame was rendered.
	MGVK_ProcessDescriptorCaches(device, device->frame);

	// MGVK_DestroyFrameResources uses currentFrame and device->freeFrames to calculate age.
	// We should pass the device->frame rather than swapchain_image_index.
	// Otherwise age calculation will underflow.
	MGVK_DestroyFrameResources(device, device->frame, false);

	frame.uniformOffset = 0;
	if (frame.uniforms == NULL)
	{
		mgint ringbufferSize = MGC_Config_GetInt(MGPlatformConfigKey::VulkanUniformRingbufferSize);
		frame.uniforms = MGVK_Buffer_Create(device, MGBufferType::Constant, ringbufferSize, true);
		VK_SET_OBJECT_NAME(device->device, frame.uniforms->buffer, VK_OBJECT_TYPE_BUFFER, "MGVK_FrameState.uniforms->buffer");
	}

	MGVK_BeginCommandBuffer(frame.commandBuffer);

	//device->dynamicOffsets[0] = 0;
	//device->dynamicOffsets[1] = 0;

	frame.is_recording = true;
}

mgint MGG_GraphicsDevice_BeginFrame(MGG_GraphicsDevice* device)
{
	assert(device != nullptr);

	// We do nothing here... everything is handled in Present().
	return device->frameIndex;
}

void MGG_GraphicsDevice_Clear(MGG_GraphicsDevice* device, MGClearOptions options, Vector4& color, mgfloat depth, mgint stencil)
{
	assert(device != nullptr);

	// Make sure something was set to be cleared.
	if ((mgint)options == 0)
		return;

	auto& frame = device->frames[device->frameIndex];
	assert(frame.is_recording);

	if (!MGVK_UpdateRenderPass(device, device->frame, frame.commandBuffer))
		return;

	int num_attachments = 0;

	VkClearAttachment attachments[5];
	memset(attachments, 0, sizeof(attachments));

	auto targets = device->pipelineState.targets;

	if (((int)options & (int)MGClearOptions::Target) != 0)
	{
		for (int i = 0; i < targets->set.numTargets; i++)
		{
			VkClearAttachment* attachment = &attachments[num_attachments];
			attachment->aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
			attachment->colorAttachment = i;
			attachment->clearValue.color.float32[0] = color.X;
			attachment->clearValue.color.float32[1] = color.Y;
			attachment->clearValue.color.float32[2] = color.Z;
			attachment->clearValue.color.float32[3] = color.W;
			num_attachments++;
		}
	}

	bool clearDepth = ((int)options & (int)MGClearOptions::DepthBuffer) != 0;
	bool clearStencil = ((int)options & (int)MGClearOptions::Stencil) != 0;
	if (clearDepth || clearStencil)
	{
		VkClearAttachment* attachment = &attachments[num_attachments];

		if (clearDepth)
			attachment->aspectMask |= VK_IMAGE_ASPECT_DEPTH_BIT;
		if (clearStencil)
			attachment->aspectMask |= VK_IMAGE_ASPECT_STENCIL_BIT;

		auto depthTexture = targets->set.targets[0]->depthTexture;
		if (depthTexture) {
			attachment->aspectMask &= DetermineAspectMask(depthTexture->info.format);
		}
		else {
			attachment->aspectMask = 0;
		}

		if (attachment->aspectMask != 0)
		{
			attachment->clearValue.depthStencil.depth = depth;
			attachment->clearValue.depthStencil.stencil = stencil;
			num_attachments++;
		}
	}

	VkClearRect rect;
	rect.rect.offset.x = 0;
	rect.rect.offset.y = 0;
	rect.baseArrayLayer = 0;
	rect.layerCount = 1;

	// Clear always clears the entire target.
	rect.rect.extent.width = targets->width;
	rect.rect.extent.height = targets->height;

	vkCmdClearAttachments(frame.commandBuffer, num_attachments, attachments, 1, &rect);
}

static void MGVK_DestroyTargetSets(MGG_GraphicsDevice* device, std::function<bool(const MGVK_TargetSetCache*)> compare)
{
	auto& cache = device->targetCache;
	auto itr = cache.cbegin();

	while (itr != cache.cend())
	{
		if (!compare(itr->second))
			itr++;
		else
		{
			if (device->pipelineState.targets == itr->second)
			{
				device->pipelineState.targets = nullptr;
				device->renderTargetDirty = true;
			}

            for (int i = 0; i < MGVK_NUM_TARGETS; ++i) {
                auto& view = itr->second->arraySlicesViews[i];
                if (view.has_value()) {
                    vkDestroyImageView(device->device, view.value(), nullptr);
                }
            }
			vkDestroyFramebuffer(device->device, itr->second->framebuffer, nullptr);
			vkDestroyRenderPass(device->device, itr->second->renderPass, nullptr);
			delete itr->second;
			cache.erase(itr++);
		}
	}
}

static void MGVK_DestroyPipelines(MGG_GraphicsDevice* device, std::function<bool(const MGVK_PipelineState&)> compare)
{
	auto& pipelines = device->pipelines;
	auto itr = pipelines.cbegin();

	while (itr != pipelines.cend())
	{
		if (!compare(itr->second.state))
			itr++;
		else
		{
			vkDestroyPipeline(device->device, itr->second.cache, nullptr);
			pipelines.erase(itr++);
		}
	}
}

static void MGVK_DestroyFrameResources(MGG_GraphicsDevice* device, FrameCounter currentFrame, mgbyte free_all)
{
	assert(device != nullptr);

	// Delete resources that haven't been used in a few frames
	{
		while (!device->destroyBuffers.empty())
		{
			auto buffer = device->destroyBuffers.front();
			auto diff = currentFrame - buffer->frame;
			if (!free_all && diff < device->freeFrames)
				break;

			device->destroyBuffers.pop();
			vmaDestroyBuffer(device->allocator, buffer->buffer, buffer->allocation);
			delete buffer;
		}

		while (!device->destroyTextures.empty())
		{
			auto texture = device->destroyTextures.front();
			auto diff = currentFrame - texture->frame;
			if (!free_all && diff < device->freeFrames)
				break;

			device->destroyTextures.pop();

			{
				std::lock_guard lock(device->transferMutex);
				MGVK_WaitPendingTransfers(device, texture);
			}

			if (texture->isTarget)
			{
				MGVK_DestroyPipelines(device, [texture](const MGVK_PipelineState& s)
				{
					// Just being defensive. s.targets should'nt be null.
					// I want to make sure swap-chain cleanup won't have an impact here.
					if (!s.targets)
					{
						return false;
					}

					return	s.targets->set.targets[0] == texture ||
						s.targets->set.targets[1] == texture ||
						s.targets->set.targets[2] == texture ||
						s.targets->set.targets[3] == texture;
				});

				MGVK_DestroyTargetSets(device, [texture](const MGVK_TargetSetCache* s)
				{
					return	s->set.targets[0] == texture ||
						s->set.targets[1] == texture ||
						s->set.targets[2] == texture ||
						s->set.targets[3] == texture;
				});
			}

			if (texture->target_view != VK_NULL_HANDLE)
				vkDestroyImageView(device->device, texture->target_view, nullptr);
			if (texture->view != VK_NULL_HANDLE)
				vkDestroyImageView(device->device, texture->view, nullptr);

			if (texture->msImage != VK_NULL_HANDLE)
			{
				vkDestroyImageView(device->device, texture->resolve_view, nullptr);
				vmaDestroyImage(device->allocator, texture->msImage, texture->msAllocation);
			}

			if (texture->allocation != VK_NULL_HANDLE)
			{
				vmaDestroyImage(device->allocator, texture->image, texture->allocation);
			}
			mg_remove(device->all_textures, texture);
			delete texture;
		}

		while (device->destroyBlendStates.size() > 0)
		{
			auto state = device->destroyBlendStates.front();
			auto diff = currentFrame - state->frame;
			if (!free_all && diff < device->freeFrames)
				break;

			device->destroyBlendStates.pop();

			MGVK_DestroyPipelines(device, [state](const MGVK_PipelineState& s) { return s.blendState == state; });
			delete state;
		}

		while (device->destroyRasterizerStates.size() > 0)
		{
			auto state = device->destroyRasterizerStates.front();
			auto diff = currentFrame - state->frame;
			if (!free_all && diff < device->freeFrames)
				break;

			device->destroyRasterizerStates.pop();

			MGVK_DestroyPipelines(device, [state](const MGVK_PipelineState& s) { return s.rasterizerState == state; });
			delete state;
		}

		while (device->destroyDepthStencilStates.size() > 0)
		{
			auto state = device->destroyDepthStencilStates.front();
			auto diff = currentFrame - state->frame;
			if (!free_all && diff < device->freeFrames)
				break;

			device->destroyDepthStencilStates.pop();

			MGVK_DestroyPipelines(device, [state](const MGVK_PipelineState& s) { return s.depthStencilState == state; });
			delete state;
		}

		while (device->destroySamplers.size() > 0)
		{
			auto sampler = device->destroySamplers.front();
			device->destroySamplers.pop();
			vkDestroySampler(device->device, sampler->sampler, nullptr);
			delete sampler;
		}
	}
}

void MGVK_WaitPendingTransfers(MGG_GraphicsDevice* device, MGG_Texture* texture)
{
	auto& transfers = device->pendingTransfers;

	for (size_t i = 0; i < transfers.size();)
	{
		auto& pending = transfers[i];
		if (texture != nullptr && pending.owner != texture)
		{
			i++;
			continue;
		}

		vkWaitForFences(device->device, 1, &pending.done, VK_TRUE, UINT64_MAX);

		vkFreeCommandBuffers(device->device, device->transferPool, 1, &pending.cmd);
		vmaDestroyBuffer(device->allocator, pending.staging.buffer, pending.staging.allocation);
		vkDestroyFence(device->device, pending.done, nullptr);

		transfers[i] = transfers.back();
		transfers.pop_back();
	}

}

void MGVK_CleanupPendingTransfers(MGG_GraphicsDevice* device)
{
	bool reset = false;
	auto& transfers = device->pendingTransfers;
	for (size_t i = 0; i < transfers.size(); )
	{
		auto& pending = transfers[i];
		VkResult res = vkGetFenceStatus(device->device, pending.done);
		if (res == VK_NOT_READY)
		{
			i++;
			continue;
		}

		vkFreeCommandBuffers(device->device, device->transferPool, 1, &pending.cmd);
		vmaDestroyBuffer(device->allocator, pending.staging.buffer, pending.staging.allocation);
		vkDestroyFence(device->device, pending.done, nullptr);

		transfers[i] = transfers.back();
		transfers.pop_back();
		reset = true;
	}

	if (reset && transfers.size() == 0)
	{
		vkResetCommandPool(device->device, device->transferPool, VK_COMMAND_POOL_RESET_RELEASE_RESOURCES_BIT);
	}
}

void MGG_GraphicsDevice_Present(MGG_GraphicsDevice* device, mgint currentFrame, mgint syncInterval)
{
	assert(device != nullptr);
	assert(syncInterval >= 0);
	assert(currentFrame >= 0);
	assert((device->frame % device->swapchainCount) == currentFrame);


	auto frameIndex = currentFrame % device->swapchainCount;

	auto& frame = device->frames[device->frameIndex];
	assert(frame.is_recording);

	MGVK_EndRenderPass(device, frame.commandBuffer);

	bool hasSwapchainImage = device->swapchain != VK_NULL_HANDLE && frame.image_index != -1;
	VkResult res;

	{
		std::lock_guard lock(device->queueMutex);

		res = vkEndCommandBuffer(frame.commandBuffer);
		VK_CHECK_RESULT(res);
		frame.is_recording = false;

		VkSemaphore waits[] = { frame.imageAcquiredSemaphore };
		VkPipelineStageFlags waitFlags[] = { VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT };

		VkSubmitInfo submitInfo = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
		submitInfo.pNext = nullptr;
		submitInfo.commandBufferCount = 1;
		submitInfo.pCommandBuffers = &frame.commandBuffer;

		if (hasSwapchainImage)
		{
			auto& swap = device->swapchains[frame.image_index];
			submitInfo.waitSemaphoreCount = 1;
			submitInfo.pWaitSemaphores = waits;
			submitInfo.pWaitDstStageMask = waitFlags;
			submitInfo.signalSemaphoreCount = 1;
			submitInfo.pSignalSemaphores = &swap.renderCompleteSemaphore;
		}

		res = vkQueueSubmit(device->queue, 1, &submitInfo, frame.completedFence);

		if (hasSwapchainImage)
		{
			auto& swap = device->swapchains[frame.image_index];
			VkPresentInfoKHR presentInfo = { VK_STRUCTURE_TYPE_PRESENT_INFO_KHR };
			presentInfo.waitSemaphoreCount = 1;
			presentInfo.pWaitSemaphores = &swap.renderCompleteSemaphore;
			presentInfo.swapchainCount = 1;
			presentInfo.pSwapchains = &device->swapchain;
			presentInfo.pImageIndices = &frame.image_index;
			res = vkQueuePresentKHR(device->queue, &presentInfo);
		}
	}

	frame.image_index = -1;
	frame.is_rendering = true;

	// Cleanup any finished transfers as they may be
	// done after the block waiting for the present.
	{
		std::lock_guard lock(device->transferMutex);
		MGVK_CleanupPendingTransfers(device);
	}

	if (res == VK_ERROR_OUT_OF_DATE_KHR)
	{
		// This will happen if the window is minimized too.
		printf("Swapchain out of date. Recreating swapchain...\n");

		MGVK_RecreateSwapChain(device);

		if (device->swapchain == VK_NULL_HANDLE)
			printf("Couldn't recreate swapchain!\n");
	}
	else if (res == VK_SUBOPTIMAL_KHR)
	{
		// Intentionally ignored. The swapchain is still presentable.
		// This fires when the swapchain size differs from the window size.
		// macOS or Wayland compositors perform scaling, so this is not an error.
	}
	else
	{
		VK_CHECK_RESULT(res);
	}

	if (!hasSwapchainImage && device->swapchain == VK_NULL_HANDLE)
	{
		// No active swapchain and it wasn't automatically recreated by VK_ERROR_OUT_OF_DATE_KHR above.
		// This is to ensure we don't have an issue while recovering from a minimized window,
		// or some similar edge case.
		MGVK_RecreateSwapChain(device);
	}
	else if (hasSwapchainImage
		&& device->swapchain != VK_NULL_HANDLE
		&& (device->actualSwapchainWidth != device->swapchainWidth
			|| device->actualSwapchainHeight != device->swapchainHeight))
	{
		// The swapchain was previously clamped to an older surface extent.
		// Recreate it if the surface capabilities now match the requested size.
		VkSurfaceCapabilitiesKHR surface_capabilities;
		VkResult capabilitiesResult = vkGetPhysicalDeviceSurfaceCapabilitiesKHR(device->physicalDevice, device->surface, &surface_capabilities);

		if (capabilitiesResult == VK_SUCCESS && surface_capabilities.maxImageExtent.width > 0 && surface_capabilities.maxImageExtent.height > 0)
		{
			uint32_t expectedWidth = std::clamp(device->swapchainWidth,
				surface_capabilities.minImageExtent.width,
				surface_capabilities.maxImageExtent.width);

			uint32_t expectedHeight = std::clamp(device->swapchainHeight,
				surface_capabilities.minImageExtent.height,
				surface_capabilities.maxImageExtent.height);

			if (expectedWidth != device->actualSwapchainWidth || expectedHeight != device->actualSwapchainHeight)
			{
				MGVK_RecreateSwapChain(device);
			}
		}
	}

	// Move the pending buffers to the free list
	// for reuse on the next frame.
	if (device->pending != nullptr)
	{
		auto last = device->pending;
		while (true)
		{
			if (last->next == nullptr)
				break;
			last = last->next;
		}

		last->next = device->free;
		device->free = device->pending;
		device->pending = nullptr;
	}

	// Buffers discarded this frame can be moved
	// into the pending list for a future frame.
	device->pending = device->discarded;
	device->discarded = nullptr;

	{
		std::lock_guard lock(device->queueMutex);

		// Increment to the next frame.
		++device->frame;
		device->frameIndex = device->frame % device->swapchainCount;

		// Get the next swap frame here so that any blocking
		// waiting for the GPU to finish occurs during Present.
		MGVK_PrepareFrame(device);
	}
}

void MGG_GraphicsDevice_SetBlendState(MGG_GraphicsDevice* device, MGG_BlendState* state, mgfloat factorR, mgfloat factorG, mgfloat factorB, mgfloat factorA)
{
	assert(device != nullptr);
	assert(state != nullptr);

	if (device->pipelineState.blendState != state)
	{
		device->pipelineStateDirty = true;
		device->pipelineState.blendState = state;
	}

	if (device->blendFactor[0] != factorR ||
		device->blendFactor[1] != factorG ||
		device->blendFactor[2] != factorB ||
		device->blendFactor[3] != factorA)
	{
		device->blendFactor[0] = factorR;
		device->blendFactor[1] = factorG;
		device->blendFactor[2] = factorB;
		device->blendFactor[3] = factorA;
		device->blendFactorDirty = true;
	}
}

void MGG_GraphicsDevice_SetDepthStencilState(MGG_GraphicsDevice* device, MGG_DepthStencilState* state)
{
	assert(device != nullptr);
	assert(state != nullptr);

	if (device->pipelineState.depthStencilState != state)
	{
		device->pipelineStateDirty = true;
		device->pipelineState.depthStencilState = state;
	}
}

void MGG_GraphicsDevice_SetRasterizerState(MGG_GraphicsDevice* device, MGG_RasterizerState* state)
{
	assert(device != nullptr);
	assert(state != nullptr);

	if (device->pipelineState.rasterizerState != state)
	{
		device->pipelineStateDirty = true;
		device->pipelineState.rasterizerState = state;
	}
}

void MGG_GraphicsDevice_GetTitleSafeArea(mgint& x, mgint& y, mgint& width, mgint& height)
{
	// Nothing for PC here unless we want to support
	// things like Steam TV modes and we need platform
	// specific calls for that.
}

void MGG_GraphicsDevice_SetViewport(MGG_GraphicsDevice* device, mgint x, mgint y, mgint width, mgint height, mgfloat minDepth, mgfloat maxDepth)
{
	assert(device != nullptr);

	VkViewport& viewport = device->viewport;
	viewport.x = x;
	viewport.y = y;
	viewport.width = width;
	viewport.height = height;
	viewport.minDepth = minDepth;
	viewport.maxDepth = maxDepth;

	auto& frame = device->frames[device->frameIndex];
	assert(frame.is_recording);

	vkCmdSetViewport(frame.commandBuffer, 0, 1, &viewport);
}

void MGG_GraphicsDevice_SetScissorRectangle(MGG_GraphicsDevice* device, mgint x, mgint y, mgint width, mgint height)
{
	assert(device != nullptr);

	VkRect2D& scissor = device->scissor;
	scissor.offset.x = x;
	scissor.offset.y = y;
	scissor.extent.width = width;
	scissor.extent.height = height;
	device->scissorDirty = true;
}

void MGG_GraphicsDevice_SetRenderTargets(MGG_GraphicsDevice* device, MGG_Texture** targets, mgint* arraySlices, mgint count)
{
	assert(device != nullptr);

	auto& frame = device->frames[device->frameIndex];

	if (targets == nullptr || count == 0)
	{
		if (device->swapchain == VK_NULL_HANDLE || frame.image_index == -1)
		{
			// No swapchain image this frame:
			// Unbind everything so that backbuffer draws are skipped,
			// instead of landing in the previously bound render target.
			MGVK_EndRenderPass(device, frame.commandBuffer);
			for (int i = 0; i < MGVK_NUM_TARGETS; i++)
			{
				device->targets.targets[i] = nullptr;
				device->targets.arraySlices[i] = std::nullopt;
			}
			device->targets.numTargets = 0;
			device->pipelineStateDirty = true;
			device->renderTargetDirty = true;

			return;
		}

		device->targets.targets[0] = device->swapchains[frame.image_index].texture;
		memset(device->targets.targets + 1, 0, sizeof(MGG_Texture*) * (MGVK_NUM_TARGETS - 1));

		device->targets.numTargets = 1;
        for (int i = 0; i < MGVK_NUM_TARGETS; i++)
            device->targets.arraySlices[i] = std::nullopt;
	}
	else
	{
        for (int i = 0; i < MGVK_NUM_TARGETS; i++)
        {
            if (i < count)
            {
				device->targets.targets[i] = targets[i];
				if (arraySlices && arraySlices[i] >= 0)
					device->targets.arraySlices[i] = arraySlices[i];
            }
            else
            {
				device->targets.targets[i] = nullptr;
                device->targets.arraySlices[i] = std::nullopt;
            }
        }

		device->targets.numTargets = count;
	}

	device->pipelineStateDirty = true;
	device->renderTargetDirty = true;
}

void MGG_GraphicsDevice_SetConstantBuffer(MGG_GraphicsDevice* device, MGShaderStage stage, mgint slot, MGG_Buffer* buffer)
{
	assert(device != nullptr);
	assert(buffer != nullptr);

	// TODO: slot ??

	MGG_Buffer** uniforms = device->uniforms;

	if (uniforms[(int)stage] != buffer)
	{
		uniforms[(int)stage] = buffer;
		device->uniformsDirty |= 1 << (int)stage;
	}
	else
	{
		if (buffer->dirty)
			device->uniformsDirty |= 1 << (int)stage;
	}
}

void MGG_GraphicsDevice_SetTexture(MGG_GraphicsDevice* device, MGShaderStage stage, mgint slot, MGG_Texture* texture)
{
	assert(device != nullptr);
	assert(slot >= 0);
	assert(slot < MAX_TEXTURE_SLOTS);

	device->textures[(mgint)stage][slot] = texture;
	device->textureSamplerDirty |= 1 << slot;
}

void MGG_GraphicsDevice_SetSamplerState(MGG_GraphicsDevice* device, MGShaderStage stage, mgint slot, MGG_SamplerState* state)
{
	assert(device != nullptr);
	assert(slot >= 0);
	assert(slot < MAX_TEXTURE_SLOTS);

	device->samplers[(mgint)stage][slot] = state;
	device->textureSamplerDirty |= 1 << slot;
}

void MGG_GraphicsDevice_SetIndexBuffer(MGG_GraphicsDevice* device, MGIndexElementSize size, MGG_Buffer* buffer)
{
	assert(device != nullptr);
	assert(buffer != nullptr);

	device->indexBuffer = buffer;
	device->indexBufferSize = size;
}

void MGG_GraphicsDevice_SetVertexBuffer(MGG_GraphicsDevice* device, mgint slot, MGG_Buffer* buffer, mgint vertexOffset)
{
	assert(device != nullptr);
	assert(buffer != nullptr);

	assert(slot >= 0 && slot < 8);

	device->vertexBuffers[slot] = buffer;
	device->vertexOffsets[slot] = vertexOffset;
	device->vertexBuffersDirty |= 1 << slot;
}

void MGG_GraphicsDevice_SetShader(MGG_GraphicsDevice* device, MGShaderStage stage, MGG_Shader* shader)
{
	assert(device != nullptr);
	assert(shader != nullptr);
	assert(shader->stage == stage);

	device->shaders[(mgint)stage] = shader;
	device->shaderDirty = true;
}

void MGG_GraphicsDevice_SetInputLayout(MGG_GraphicsDevice* device, MGG_InputLayout* layout)
{
	assert(device != nullptr);
	assert(layout != nullptr);

	if (layout != device->pipelineState.layout)
	{
		device->pipelineStateDirty = true;
		device->pipelineState.layout = layout;
	}
}

void MGVK_GetTransition(	VkImageLayout oldLayout,
							VkImageLayout newLayout,
							VkAccessFlags& srcAccessMask,
							VkAccessFlags& dstAccessMask,
							VkPipelineStageFlags& sourceStage,
							VkPipelineStageFlags& destinationStage)
{
	if (oldLayout == VK_IMAGE_LAYOUT_UNDEFINED && newLayout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL)
	{
		srcAccessMask = 0;
		dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		sourceStage |= VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
		destinationStage |= VK_PIPELINE_STAGE_TRANSFER_BIT;
	}
	else if (oldLayout == VK_IMAGE_LAYOUT_UNDEFINED && newLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
	{
		srcAccessMask = 0;
		dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
		sourceStage |= VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
		destinationStage |= VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
	}
	else if (oldLayout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL && newLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
	{
		srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
		sourceStage |= VK_PIPELINE_STAGE_TRANSFER_BIT;
		destinationStage |= VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
	}
	else if (oldLayout == VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL)
	{
		srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
		dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
		sourceStage |= VK_PIPELINE_STAGE_TRANSFER_BIT;
		destinationStage |= VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;

		if (newLayout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL)
			dstAccessMask |= VK_ACCESS_SHADER_WRITE_BIT;
	}
	else if (newLayout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL)
	{
		srcAccessMask = 0;
		dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
		sourceStage |= VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
		destinationStage |= VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
	}
	else if (newLayout == VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL)
	{
		srcAccessMask = 0;
		dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
		sourceStage |= VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
		destinationStage |= VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
	}
	else if (oldLayout == VK_IMAGE_LAYOUT_PRESENT_SRC_KHR && newLayout == VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL)
	{
		srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
		dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
		sourceStage |= VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
		destinationStage |= VK_PIPELINE_STAGE_TRANSFER_BIT;
	}
	else if (oldLayout == VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL && newLayout == VK_IMAGE_LAYOUT_PRESENT_SRC_KHR)
	{
		srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
		dstAccessMask = VK_ACCESS_MEMORY_READ_BIT;
		sourceStage |= VK_PIPELINE_STAGE_TRANSFER_BIT;
		destinationStage |= VK_PIPELINE_STAGE_TRANSFER_BIT;
	}
	else if (oldLayout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL && newLayout == VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL)
	{
		srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
		dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
		sourceStage |= VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
		destinationStage |= VK_PIPELINE_STAGE_TRANSFER_BIT;
	}
	else if (oldLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL && newLayout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL)
	{
		srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
		dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		sourceStage |= VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
		destinationStage |= VK_PIPELINE_STAGE_TRANSFER_BIT;
	}
	else if (oldLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL && newLayout == VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL)
	{
		srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
		dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
		sourceStage |= VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
		destinationStage |= VK_PIPELINE_STAGE_TRANSFER_BIT;
	}
	else if (oldLayout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL && newLayout == VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL)
	{
		srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
		sourceStage |= VK_PIPELINE_STAGE_TRANSFER_BIT;
		destinationStage |= VK_PIPELINE_STAGE_TRANSFER_BIT;
	}
	else
	{
		fprintf(stderr, "Warning: Potentially unhandled layout transition from %d to %d in %s:%d\n", oldLayout, newLayout, __FILE__, __LINE__);
		srcAccessMask = 0;
		dstAccessMask = 0;
		sourceStage |= VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
		destinationStage |= VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT;
	}
}

static void MGVK_CmdTransitionImageLayout(
	VkCommandBuffer cmd,
	VkImage image,
	VkImageLayout oldLayout,
	VkImageLayout newLayout,
	VkImageAspectFlags aspectMask,
	uint32_t baseMipLevel,
	uint32_t levelCount,
	uint32_t baseArrayLayer,
	uint32_t layerCount)
{
	VkImageMemoryBarrier barrier = {};
	barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
	barrier.oldLayout = oldLayout;
	barrier.newLayout = newLayout;
	barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	barrier.image = image;
	barrier.subresourceRange.aspectMask = aspectMask;
	barrier.subresourceRange.baseMipLevel = baseMipLevel;
	barrier.subresourceRange.levelCount = levelCount;
	barrier.subresourceRange.baseArrayLayer = baseArrayLayer;
	barrier.subresourceRange.layerCount = layerCount;

	VkPipelineStageFlags sourceStage = 0;
	VkPipelineStageFlags destinationStage = 0;

	MGVK_GetTransition(oldLayout, newLayout, barrier.srcAccessMask, barrier.dstAccessMask, sourceStage, destinationStage);

	vkCmdPipelineBarrier(
		cmd,
		sourceStage, destinationStage,
		0,
		0, nullptr,
		0, nullptr,
		1, &barrier
	);
}

static void MGVK_CmdCopyBufferToImage(
	VkCommandBuffer cmds,
	VkBuffer buffer,
	VkImage image,
	int32_t x, int32_t y, int32_t z,
	int32_t level,
	int32_t slice,
	uint32_t width, uint32_t height, uint32_t depth)
{
	VkBufferImageCopy region = {};
	region.bufferOffset = 0;
	region.bufferRowLength = 0;
	region.bufferImageHeight = 0;

	region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
	region.imageSubresource.mipLevel = level;
	region.imageSubresource.baseArrayLayer = slice;
	region.imageSubresource.layerCount = 1;

	region.imageOffset = { x, y, z };
	region.imageExtent = { width, height, depth };

	vkCmdCopyBufferToImage(cmds, buffer, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
}

static void MGVK_CmdCopyImageToBuffer(
	VkCommandBuffer cmds,
	VkImage image,
	VkBuffer buffer,
	int32_t x, int32_t y, int32_t z,
	int32_t level,
	int32_t slice,
	uint32_t width, uint32_t height, uint32_t depth,
	VkImageAspectFlags aspectMask)
{
	VkBufferImageCopy region = {};
	region.bufferOffset = 0;
	region.bufferRowLength = 0;
	region.bufferImageHeight = 0;

	region.imageSubresource.aspectMask = aspectMask;
	region.imageSubresource.mipLevel = level;
	region.imageSubresource.baseArrayLayer = slice;
	region.imageSubresource.layerCount = 1;

	region.imageOffset = { x, y, z };
	region.imageExtent = { width, height, depth };

	vkCmdCopyImageToBuffer(cmds, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer, 1, &region);
}

static bool MGVK_UpdateRenderPass(MGG_GraphicsDevice* device, FrameCounter currentFrame, VkCommandBuffer commandBuffer)
{
    const int MAX_ATTACHMENTS = 6;

	if (device->targets.targets[0] == nullptr)
		return false;

	if (device->inRenderPass && !device->renderTargetDirty)
		return true;

	MGVK_EndRenderPass(device, commandBuffer);

	// Are these targets being used for the first time this frame?
	for (int i = 0; i < MGVK_NUM_TARGETS; i++)
	{
		auto& target = device->targets.targets[i];
		if (target == nullptr)
		{
			device->targets.firstUse[i] = false;
			continue;
		}

		device->targets.firstUse[i] = target->writeFrame != currentFrame;

		// Mark the targets as being written to this frame.
		target->writeFrame = currentFrame;
	}

	// Lookup the texture set in the cache.
	const uint32_t hash = MG_ComputeHash((mgbyte*)&device->targets, sizeof(MGVK_TargetSet));
	MGVK_TargetSetCache* cached = device->targetCache[hash];

	if (!cached)
	{
		cached = new MGVK_TargetSetCache();
		cached->set = device->targets;

		auto first = cached->set.targets[0];
		assert(first);
		cached->width = first->info.extent.width;
		cached->height = first->info.extent.height;
        bool isMsaa = first->multiSampleCount > 1;

        VkImageView attachments[MAX_ATTACHMENTS];
        VkAttachmentReference color_attachments[MAX_ATTACHMENTS];
		VkAttachmentReference depth_stencil_attachment;
        VkAttachmentReference resolve_attachment_ref = {};
        VkAttachmentDescription attachment_descs[MAX_ATTACHMENTS];
		memset(attachment_descs, 0, sizeof(attachment_descs));
		int num_attachments = 0;
		int num_color_attachments = 0;

		for (int i = 0; i < cached->set.numTargets; i++)
		{
			auto target = cached->set.targets[i];
			auto firstUse = cached->set.firstUse[i];
            auto layer = cached->set.arraySlices[i];
			assert(target);

            VkImageView viewToUse;
            if (target->isTarget && layer.has_value())
            {
                VkImageViewCreateInfo ivci = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
                ivci.image = isMsaa ? target->msImage : target->image; // Fix for MRT!
                ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
                ivci.format = target->info.format;
                ivci.subresourceRange.aspectMask = DetermineAspectMask(target->info.format);
                ivci.subresourceRange.baseMipLevel = 0;
                ivci.subresourceRange.levelCount = 1;
                ivci.subresourceRange.baseArrayLayer = layer.value();
                ivci.subresourceRange.layerCount = 1;

                VkResult res = vkCreateImageView(device->device, &ivci, nullptr, &viewToUse);
                VK_CHECK_RESULT(res);
                VK_SET_OBJECT_NAME(device->device, viewToUse, VK_OBJECT_TYPE_IMAGE_VIEW, "MGVK_TargetSetCache.arrayLayerViews[%d] (hash: %u)", i, hash);

                cached->arraySlicesViews[i] = viewToUse;
            }
            else
            {
                viewToUse = target->target_view;
                cached->arraySlicesViews[i] = std::nullopt;
            }
            attachments[num_attachments] = viewToUse;

			color_attachments[num_attachments].attachment = num_attachments;
			color_attachments[num_attachments].layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

            auto& desc = attachment_descs[num_attachments];
            desc.format = target->info.format;
            desc.samples = ToVkSampleCount(target->multiSampleCount);

            if (isMsaa)
            {
				desc.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
				desc.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
				desc.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
				desc.stencilStoreOp = VK_ATTACHMENT_STORE_OP_STORE;
                desc.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
				desc.finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            }
            else
            {
                desc.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
                desc.stencilStoreOp = VK_ATTACHMENT_STORE_OP_STORE;

                if (target->isSwapchain)
                {
                    desc.loadOp = firstUse ? VK_ATTACHMENT_LOAD_OP_DONT_CARE : VK_ATTACHMENT_LOAD_OP_LOAD;
                    desc.stencilLoadOp = firstUse ? VK_ATTACHMENT_LOAD_OP_DONT_CARE : VK_ATTACHMENT_LOAD_OP_LOAD;
                    desc.initialLayout = firstUse ? VK_IMAGE_LAYOUT_UNDEFINED : VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
                    desc.finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
                }
                else
                {
                    desc.loadOp = firstUse ? VK_ATTACHMENT_LOAD_OP_DONT_CARE : VK_ATTACHMENT_LOAD_OP_LOAD;
                    desc.stencilLoadOp = firstUse ? VK_ATTACHMENT_LOAD_OP_DONT_CARE : VK_ATTACHMENT_LOAD_OP_LOAD;
                    desc.initialLayout = firstUse ? VK_IMAGE_LAYOUT_UNDEFINED : target->optimal_layout;
                    desc.finalLayout = target->optimal_layout;
                }
            }

			num_attachments++;
			num_color_attachments++;
		}

		auto depth = cached->set.targets[0]->depthTexture;
		if (depth)
		{
			bool firstUse = cached->set.firstUse[0];

			depth_stencil_attachment.attachment = num_attachments;
			depth_stencil_attachment.layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

			attachments[num_attachments] = depth->target_view;

            auto& desc = attachment_descs[num_attachments];
            desc.format = depth->info.format;
            desc.samples = ToVkSampleCount(depth->multiSampleCount);
            desc.loadOp = firstUse ? VK_ATTACHMENT_LOAD_OP_DONT_CARE : VK_ATTACHMENT_LOAD_OP_LOAD;
            desc.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            desc.stencilLoadOp = firstUse ? VK_ATTACHMENT_LOAD_OP_DONT_CARE : VK_ATTACHMENT_LOAD_OP_LOAD;
            desc.stencilStoreOp = VK_ATTACHMENT_STORE_OP_STORE;
            desc.initialLayout = firstUse ? VK_IMAGE_LAYOUT_UNDEFINED : VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
            desc.finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
			num_attachments++;
		}

		if (isMsaa)
		{
			// Setup the resolve attachment which is the normal
			// color target without MSAA.

			auto firstTarget = cached->set.targets[0];
			attachments[num_attachments] = firstTarget->resolve_view;

			resolve_attachment_ref.attachment = num_attachments;
			resolve_attachment_ref.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

			auto& desc = attachment_descs[num_attachments];
			desc.format = firstTarget->info.format;
			desc.samples = VK_SAMPLE_COUNT_1_BIT;
			desc.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
			desc.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
			desc.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
			desc.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
			desc.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
			desc.finalLayout = firstTarget->isSwapchain ? VK_IMAGE_LAYOUT_PRESENT_SRC_KHR : firstTarget->optimal_layout;

			num_attachments++;
		}

		{
			VkSubpassDescription subpass_desc = {};
			subpass_desc.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
			subpass_desc.colorAttachmentCount = num_color_attachments;
			subpass_desc.pColorAttachments = color_attachments;

            if (isMsaa)
                subpass_desc.pResolveAttachments = &resolve_attachment_ref;

			if (depth)
				subpass_desc.pDepthStencilAttachment = &depth_stencil_attachment;

			// Add subpass dependencies for proper synchronization
			VkSubpassDependency dependencies[2];
			VkRenderPassCreateInfo create_info = { VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO };
			create_info.attachmentCount = num_attachments;
			create_info.pAttachments = attachment_descs;
			create_info.subpassCount = 1;
			create_info.pSubpasses = &subpass_desc;
			create_info.pDependencies = dependencies;
			if (first->isSwapchain)
			{
				create_info.dependencyCount = 1;

				dependencies[0].srcSubpass = VK_SUBPASS_EXTERNAL;
				dependencies[0].dstSubpass = 0;
				dependencies[0].srcStageMask =	VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
												VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
												VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
				dependencies[0].srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;

				dependencies[0].dstStageMask =	VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
												VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
												VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
				dependencies[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
												VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
												VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
												VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
				dependencies[0].dependencyFlags = VK_DEPENDENCY_BY_REGION_BIT;
			}
			else
			{
				create_info.dependencyCount = 2;

				dependencies[0].srcSubpass = VK_SUBPASS_EXTERNAL;
				dependencies[0].dstSubpass = 0;
				dependencies[0].srcStageMask =	VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
												VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
												VK_PIPELINE_STAGE_VERTEX_SHADER_BIT |
												VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
												VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
				dependencies[0].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
												VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;

				dependencies[0].dstStageMask =	VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
												VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
												VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
				dependencies[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
												VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
												VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
												VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
				dependencies[0].dependencyFlags = 0;

				dependencies[1].srcSubpass = 0;
				dependencies[1].dstSubpass = VK_SUBPASS_EXTERNAL;
				dependencies[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
				dependencies[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
				dependencies[1].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT;
				dependencies[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
				dependencies[1].dependencyFlags = 0;
			}

			VkResult res = vkCreateRenderPass(device->device, &create_info, nullptr, &cached->renderPass);
			VK_CHECK_RESULT(res);
			VK_SET_OBJECT_NAME(device->device, cached->renderPass, VK_OBJECT_TYPE_RENDER_PASS, "MGVK_TargetSetCache.renderPass (hash: %u)", hash);
		}

		{
			VkFramebufferCreateInfo create_info = { VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO };
			create_info.renderPass = cached->renderPass;
			create_info.attachmentCount = num_attachments;
			create_info.pAttachments = attachments;
			create_info.width = cached->width;
			create_info.height = cached->height;
			create_info.layers = 1;

			VkResult res = vkCreateFramebuffer(device->device, &create_info, nullptr, &cached->framebuffer);
			VK_CHECK_RESULT(res);
			VK_SET_OBJECT_NAME(device->device, cached->framebuffer, VK_OBJECT_TYPE_FRAMEBUFFER, "MGVK_TargetSetCache.framebuffer (hash: %u)", hash);
		}

		device->targetCache[hash] = cached;
	}

	// Track our layout changes.
	for (int i = 0; i < cached->set.numTargets; i++)
	{
		auto target = cached->set.targets[i];
		if (target->isSwapchain)
			target->layouts[0] = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
		else
			target->layouts[0] = target->optimal_layout;
	}

	// Set the cache for the changed pipeline state.
	device->pipelineState.targets = cached;

	// Setup the render pass and pipeline.
	VkRect2D render_area;
	render_area.offset.x = 0;
	render_area.offset.y = 0;
	render_area.extent.width = cached->width;
	render_area.extent.height = cached->height;

	VkRenderPassBeginInfo render_pass_begin_info = { VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO };
	render_pass_begin_info.renderPass = cached->renderPass;
	render_pass_begin_info.framebuffer = cached->framebuffer;
	render_pass_begin_info.renderArea = render_area;

	render_pass_begin_info.clearValueCount = 0;
	render_pass_begin_info.pClearValues = NULL;

	VkQueryControlFlags flags = 0;
	if (device->deviceFeatures.occlusionQueryPrecise)
		flags = VK_QUERY_CONTROL_PRECISE_BIT;

	for (auto query : device->deferredOcclusionQueries)
	{
		if (!query->gpuHasBegun)
		{
			vkCmdResetQueryPool(commandBuffer, query->queryPool, 0, 1);
			query->gpuHasBegun = true;
		}
	}

	vkCmdBeginRenderPass(commandBuffer, &render_pass_begin_info, VK_SUBPASS_CONTENTS_INLINE);

	for (auto query : device->deferredOcclusionQueries)
		vkCmdBeginQuery(commandBuffer, query->queryPool, 0, flags);

	device->inRenderPass = true;
	device->renderTargetDirty = false;
	device->pipelineStateDirty = true;
	device->deferredOcclusionQueries.clear();

	return true;
}

static int GetDescriptorPoolSize()
{
	static const int size = MGC_Config_GetInt(MGPlatformConfigKey::VulkanDescriptorPoolSize);
	return size;
}

static void MGVK_FillDescriptorSetCache(MGG_GraphicsDevice* device, MGG_Shader* shader)
{
	// Pre-fill the free descriptor sets now.
	VkDescriptorSetAllocateInfo alloc_info = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
	alloc_info.descriptorPool = shader->pool;
	alloc_info.descriptorSetCount = 1;
	alloc_info.pSetLayouts = &shader->setLayout;
	for (int i = 0; i < GetDescriptorPoolSize(); i++)
	{
		MGVK_DescriptorInfo* info = new MGVK_DescriptorInfo;
		info->frame = 0;
		shader->freeSets.push(info);

		VkResult res = vkAllocateDescriptorSets(device->device, &alloc_info, &info->set);
		VK_CHECK_RESULT(res);
		VK_SET_OBJECT_NAME(device->device, info->set, VK_OBJECT_TYPE_DESCRIPTOR_SET, "MGVK_DescriptorInfo.set (Shader id: %u, index: %d)", shader->id, i);
	}
}

static void MGVK_UpdateDescriptors(MGG_GraphicsDevice* device, FrameCounter currentFrame, MGG_Shader* shader, VkDescriptorSet* current, uint32_t* dynamicOffset)
{
	// If nothing is dirty then skip the update.
	if ((device->uniformsDirty & shader->uniformSlots) == 0 &&
		(device->textureSamplerDirty & shader->textureSlots) == 0 &&
		(device->textureSamplerDirty & shader->samplerSlots) == 0)
		return;

	// If we got here we must have some sort of bindings!
	assert(!shader->bindings.empty());

	// Apply the bindings to the new descriptor set.
	auto& frame = device->frames[device->frameIndex];
	assert(frame.is_recording);
	auto& offset = frame.uniformOffset;
	auto buffer = frame.uniforms;

	// We have some dirty state... so the descriptor
	// needs to be updated before we draw.

	MGVK_DescriptorInfo* info;

	// First generate a hash of the new state.
	uint32_t hash = MG_ComputeHash(shader->uniformSlots);
	hash = MG_ComputeHash(shader->textureSlots, hash);
	uint32_t dirty = shader->textureSlots;
	for (int i = 0; i < MAX_TEXTURE_SLOTS; i++)
	{
		uint32_t mask = 1 << i;
		if ((dirty & mask) == 0)
			continue;

		auto tex = device->textures[(mgint)shader->stage][i];
		if (!tex)
			hash = MG_ComputeHash(0, hash);
		else
		{
			tex->frame = currentFrame;
			hash = MG_ComputeHash(tex->id, hash);
		}

		auto sampler = device->samplers[(mgint)shader->stage][i];
		if (sampler)
			hash = MG_ComputeHash(sampler->id, hash);

		// Early out if there are no more used slots.
		dirty &= ~mask;
		if (!dirty)
			break;
	}

	// We hash the frameIndex because each frame in the swap chain has its
	// own uniforms buffer (device->frames[frameIndex].uniforms) that gets
	// bound to the descriptor set. If we don't, some frame will use the
	// wrong buffer if the descriptor is retrieved from the cache (and will
	// result in flickers/broken rendering).
	//
	// TO DO: refactor the descriptor cache and uniforms buffer handling so
	// that we don't create twice as much descriptor due to this.
	hash = MG_ComputeHash(device->frameIndex, hash);

	// Do we have this same descriptor cached?
	info = shader->usedSets[hash];
	if (!info)
	{
		// The descriptor wasn't cached... so we need to
		// create a new one from the free sets.
		if (shader->freeSets.size() == 0)
		{
			// Allocate more cache if empty.
			MGVK_FillDescriptorSetCache(device, shader);
		}

		assert(shader->freeSets.size() > 0);

		info = shader->freeSets.front();
		shader->freeSets.pop();

		// Cache the new or recycled set for later use.
		shader->usedSets[hash] = info;

		for (int i = 0; i < shader->bindings.size(); i++)
		{
			auto& w = shader->writes[i];
			w.dstSet = info->set;

			if (w.descriptorType == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC)
			{
				auto src = device->uniforms[(int)shader->stage + w.dstBinding];
				((VkDescriptorBufferInfo*)w.pBufferInfo)->buffer = buffer->buffer;
				((VkDescriptorBufferInfo*)w.pBufferInfo)->range = src->dataSize;
			}
			else if (w.descriptorType == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER)
			{
				int slot = w.dstBinding - 32;
				((VkDescriptorImageInfo*)w.pImageInfo)->sampler = device->samplers[(mgint)shader->stage][slot]->sampler;

				auto tex = device->textures[(mgint)shader->stage][slot];
				if (tex)
					((VkDescriptorImageInfo*)w.pImageInfo)->imageView = tex->view;
				else
					((VkDescriptorImageInfo*)w.pImageInfo)->imageView = device->nullTexture[(int)shader->textureTypes[slot]]->view;
			}
			else if (w.descriptorType == VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE)
			{
				int slot = w.dstBinding - 32;

				auto tex = device->textures[(mgint)shader->stage][slot];
				if (tex)
					((VkDescriptorImageInfo*)w.pImageInfo)->imageView = tex->view;
				else
					((VkDescriptorImageInfo*)w.pImageInfo)->imageView = device->nullTexture[(int)shader->textureTypes[slot]]->view;
			}
			else
			{
				// This should never happen!
				assert(0);
			}
		}

		vkUpdateDescriptorSets(device->device, shader->bindings.size(), shader->writes, 0, nullptr);
	}

	// Update the uniform data into the buffer.
	if (shader->uniformSlots)
	{
		for (int i = 0; i < shader->bindings.size(); i++)
		{
			auto& w = shader->writes[i];
			if (w.descriptorType == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC)
			{
				auto src = device->uniforms[(int)shader->stage + w.dstBinding];

				*dynamicOffset = offset;

				if ((offset + src->dataSize) < buffer->dataSize)
					MGVK_BufferCopyAndFlush(device, buffer, offset, src->push, src->dataSize);
				else
				{
					// TODO: Discard or wrap around?
					assert(0);
				}

				// Must meet the alignment limit for the device.
				auto alignedSize = MG_AlignUp(src->dataSize, (int)device->minUniformBufferOffsetAlignment);
				offset += alignedSize;
			}
		}
	}

	// Mark when we used this set last so we
	// can move it back the free list later.
	info->frame = currentFrame;
	*current = info->set;
}

static MGVK_Program* MGVK_ProgramGetOrCreate(MGG_GraphicsDevice* device, MGG_Shader* vertexShaderData, MGG_Shader* pixelShaderData)
{
	assert(device);
	assert(vertexShaderData);
	assert(pixelShaderData);

	uint64_t programId = ((uint64_t)vertexShaderData->id) | (((uint64_t)pixelShaderData->id) << 32);
	MGVK_Program* program = device->shader_programs[programId];
	if (program != nullptr)
		return program;

	program = new MGVK_Program();
	program->vertex = vertexShaderData;
	program->pixel = pixelShaderData;

	VkResult res;

	VkDescriptorSetLayout layouts[2];
	layouts[0] = program->vertex->setLayout;
	layouts[1] = program->pixel->setLayout;

	VkPipelineLayoutCreateInfo pipelineLayoutInfo;
	memset(&pipelineLayoutInfo, 0, sizeof(pipelineLayoutInfo));
	pipelineLayoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
	pipelineLayoutInfo.setLayoutCount = 2;
	pipelineLayoutInfo.pSetLayouts = layouts;
	pipelineLayoutInfo.pushConstantRangeCount = 0;
	pipelineLayoutInfo.pPushConstantRanges = nullptr;
	res = vkCreatePipelineLayout(device->device, &pipelineLayoutInfo, nullptr, &program->layout);
	VK_CHECK_RESULT(res);
	VK_SET_OBJECT_NAME(device->device, program->layout, VK_OBJECT_TYPE_PIPELINE_LAYOUT, "MGVK_Program.layout (id: %llu)", programId);

	device->shader_programs[programId] = program;

	return program;
}

static VkPipeline MGVK_CreatePipeline(MGG_GraphicsDevice* device)
{
	// TODO: We could hit hash collisions here, so we
	// eventually need to implement some fast hash
	// collision detection and resolution.

	// First see if we've cached this state before.
	uint32_t hash = MG_ComputeHash((mgbyte*)&device->pipelineState, sizeof(MGVK_PipelineState));
	auto itr = device->pipelines.find(hash);
	if (itr != device->pipelines.end())
		return itr->second.cache;

	VkGraphicsPipelineCreateInfo pipelineInfo;
	memset(&pipelineInfo, 0, sizeof(pipelineInfo));
	pipelineInfo.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;

	// We set the viewport and scissor dynamically.
	static const VkDynamicState dynamicStates[] = {
		VK_DYNAMIC_STATE_VIEWPORT,
		VK_DYNAMIC_STATE_SCISSOR,
		VK_DYNAMIC_STATE_BLEND_CONSTANTS,
		//VK_DYNAMIC_STATE_DEPTH_BIAS,
		//VK_DYNAMIC_STATE_DEPTH_BOUNDS,
	};
	VkPipelineDynamicStateCreateInfo dynamicState;
	memset(&dynamicState, 0, sizeof(dynamicState));
	dynamicState.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
	dynamicState.dynamicStateCount = 3;
	dynamicState.pDynamicStates = dynamicStates;
	pipelineInfo.pDynamicState = &dynamicState;


	const auto& pstate = device->pipelineState;

	// NOTE: These don't matter as we set them dynamically.
	VkPipelineViewportStateCreateInfo viewport;
	memset(&viewport, 0, sizeof(viewport));
	viewport.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
	viewport.viewportCount = 1;
	viewport.pViewports = &device->viewport;
	viewport.scissorCount = 1;
	viewport.pScissors = &device->scissor;
	pipelineInfo.pViewportState = &viewport;

	VkPipelineShaderStageCreateInfo stages[2];
	memset(stages, 0, sizeof(stages));
	stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
	stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
	stages[0].module = pstate.program->vertex->module;
	stages[0].pName = "main";
	stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
	stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
	stages[1].module = pstate.program->pixel->module;
	stages[1].pName = "main";
	pipelineInfo.stageCount = 2;
	pipelineInfo.pStages = stages;
	pipelineInfo.layout = pstate.program->layout;

	VkPipelineVertexInputStateCreateInfo vertexInputInfo;
	memset(&vertexInputInfo, 0, sizeof(vertexInputInfo));
	vertexInputInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
	vertexInputInfo.vertexBindingDescriptionCount = pstate.layout->bindings.size();
	vertexInputInfo.pVertexBindingDescriptions = pstate.layout->bindings.data();
	vertexInputInfo.vertexAttributeDescriptionCount = pstate.layout->attributes.size();
	vertexInputInfo.pVertexAttributeDescriptions = pstate.layout->attributes.data();
	pipelineInfo.pVertexInputState = &vertexInputInfo;

	VkPipelineInputAssemblyStateCreateInfo inputAssembly;
	memset(&inputAssembly, 0, sizeof(inputAssembly));
	inputAssembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
	inputAssembly.topology = pstate.topology;
	pipelineInfo.pInputAssemblyState = &inputAssembly;

	// Setup the blend, rasterizer, and depth/stencil states.
	VkPipelineColorBlendStateCreateInfo colorBlending = pstate.blendState->info;
	colorBlending.attachmentCount = pstate.targets->set.numTargets;
	pipelineInfo.pColorBlendState = &colorBlending;
	pipelineInfo.pRasterizationState = &pstate.rasterizerState->info;
	pipelineInfo.pDepthStencilState = &pstate.depthStencilState->info;

	// TODO: What state is this part of?
	VkPipelineMultisampleStateCreateInfo multisampling;
	memset(&multisampling, 0, sizeof(multisampling));
	multisampling.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
	multisampling.alphaToCoverageEnable = VK_FALSE; // Optional
	multisampling.alphaToOneEnable = VK_FALSE; // Optional
	multisampling.pSampleMask = nullptr; // Optional

	// Configure multisampling based on rasterizer state and render target
	if (pstate.rasterizerState->multiSampleAntiAlias && pstate.targets && pstate.targets->set.targets[0])
	{
		multisampling.rasterizationSamples = ToVkSampleCount(pstate.targets->set.targets[0]->multiSampleCount);

		// Enable sample shading for higher quality if supported by the device and MSAA is active
		if (device->deviceFeatures.sampleRateShading)
		{
			multisampling.sampleShadingEnable = VK_TRUE;
			multisampling.minSampleShading = 0.2f; // Run fragment shader on at least 20% of samples
		}
		else
		{
			multisampling.sampleShadingEnable = VK_FALSE;
			multisampling.minSampleShading = 1.0f;
		}
	}
	else
	{
		// No MSAA
		multisampling.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
		multisampling.sampleShadingEnable = VK_FALSE;
		multisampling.minSampleShading = 1.0f;
	}

	pipelineInfo.pMultisampleState = &multisampling;
	pipelineInfo.renderPass = pstate.targets->renderPass;

	pipelineInfo.subpass = 0;

	MGVK_PipelineCache pipeline;
	pipeline.state = device->pipelineState;

	VkResult res = vkCreateGraphicsPipelines(device->device, device->pipelineCache, 1, &pipelineInfo, nullptr, &pipeline.cache);
	VK_CHECK_RESULT(res);
	VK_SET_OBJECT_NAME(device->device, pipeline.cache, VK_OBJECT_TYPE_PIPELINE, "MGVK_PipelineCache.cache (hash: %u)", hash);

	device->pipelines[hash] = pipeline;

	return pipeline.cache;
}

static void MGVK_UpdatePipeline(MGG_GraphicsDevice* device, VkCommandBuffer commandBuffer, FrameCounter currentFrame)
{
	assert(device);

	// Make sure we know when we last used these states.
	device->pipelineState.blendState->frame = currentFrame;
	device->pipelineState.depthStencilState->frame = currentFrame;
	device->pipelineState.rasterizerState->frame = currentFrame;

	// Update the shader program.
	if (device->shaderDirty)
	{
		auto vertexShader = device->shaders[(mgint)MGShaderStage::Vertex];
		auto pixelShader = device->shaders[(mgint)MGShaderStage::Pixel];
		assert(vertexShader != nullptr);
		assert(pixelShader != nullptr);

		auto program = MGVK_ProgramGetOrCreate(device, vertexShader, pixelShader);

		if (program != device->pipelineState.program)
		{
			device->pipelineState.program = program;
			device->pipelineStateDirty = true;
		}

		device->shaderDirty = false;
	}

	// First update the pipeline if we need to.
	if (device->pipelineStateDirty)
	{
		device->pipelineStateDirty = false;

		auto pipeline = MGVK_CreatePipeline(device);
		vkCmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);

		// Since the pipeline changed we need to update other states.
		device->scissorDirty = true;
		device->uniformsDirty = 0xFFFFFFFF;
		device->textureSamplerDirty = 0xFFFFFFFF;
		device->descriptorSets[0] = nullptr;
		device->descriptorSets[1] = nullptr;
		device->dynamicOffsets[0] = 0;
		device->dynamicOffsets[1] = 0;
		device->vertexBuffersDirty = 0xFFFFFFFF;
		device->blendFactorDirty = true;

		// We need to re-apply the viewport too.
		vkCmdSetViewport(commandBuffer, 0, 1, &device->viewport);
	}

	if (device->scissorDirty)
	{
		device->scissorDirty = false;

		// If the scissor state is enabled then set the scissor rectable.
		auto rasterizerState = device->pipelineState.rasterizerState;
		if (rasterizerState->scissorTestEnable)
			vkCmdSetScissor(commandBuffer, 0, 1, &device->scissor);
		else
		{
			VkRect2D scissor;
			scissor.offset.x = 0;
			scissor.offset.y = 0;

			// When the scissor test is disabled we need to set the
			// scissor rectangle to the full size of the current target.
			auto targets = device->pipelineState.targets;
			scissor.extent.width = targets->width;
			scissor.extent.height = targets->height;

			vkCmdSetScissor(commandBuffer, 0, 1, &scissor);
		}
	}

	if (device->blendFactorDirty)
	{
		vkCmdSetBlendConstants(commandBuffer, device->blendFactor);
		device->blendFactorDirty = false;
	}

	// Do we need to update the descriptors?
	if (device->uniformsDirty || device->textureSamplerDirty)
	{
		auto program = device->pipelineState.program;

		// Update the shader bindings.
		int setCount = 0;
		int setOffset = 0;
		int offsetCount = 0;
		if (program->vertex->bindings.size() == 0)
			setOffset++;
		else
		{
			uint32_t* dynamicOffset = nullptr;
			if (program->vertex->uniformSlots)
				dynamicOffset = &device->dynamicOffsets[offsetCount++];

			MGVK_UpdateDescriptors(device, currentFrame, program->vertex, &device->descriptorSets[setCount++], dynamicOffset);
		}

		if (program->pixel->bindings.size() > 0)
		{
			uint32_t* dynamicOffset = nullptr;
			if (program->pixel->uniformSlots)
				dynamicOffset = &device->dynamicOffsets[offsetCount++];

			MGVK_UpdateDescriptors(device, currentFrame, program->pixel, &device->descriptorSets[setCount++], dynamicOffset);
		}

		// Bind the new descriptor sets.
		vkCmdBindDescriptorSets(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS,
			program->layout, setOffset, setCount, device->descriptorSets, offsetCount, device->dynamicOffsets);

		// Clear all the dirty flags.
		device->uniformsDirty = 0;
		device->textureSamplerDirty = 0;
	}

	if (device->vertexBuffersDirty)
	{
		// TODO: Fix multiple vertex streams!

		int count = 0;
		VkDeviceSize offsets[8];
		VkBuffer buffers[8];
		for (int i = 0; i < 8; i++)
		{
			offsets[i] = device->vertexOffsets[i];
			buffers[i] = nullptr;

			auto buffer = device->vertexBuffers[i];
			if (buffer)
			{
				buffer->frame = currentFrame;
				buffers[i] = buffer->buffer;
				count++;
			}
		}

		vkCmdBindVertexBuffers(commandBuffer, 0, count, buffers, offsets);

		device->vertexBuffersDirty = 0;
	}
}

static int MGVK_GetIndexCount(MGPrimitiveType primitiveType, mgint primitiveCount)
{
	switch (primitiveType)
	{
	case MGPrimitiveType::LineList:
		return primitiveCount * 2;
	case MGPrimitiveType::LineStrip:
		return primitiveCount + 1;
	case MGPrimitiveType::TriangleList:
		return primitiveCount * 3;
	case MGPrimitiveType::TriangleStrip:
		return primitiveCount + 2;
	default:
	case MGPrimitiveType::PointList:
		return primitiveCount;
	}
}

void MGG_GraphicsDevice_Draw(MGG_GraphicsDevice* device, MGPrimitiveType primitiveType, mgint vertexStart, mgint vertexCount)
{
	assert(device != nullptr);
	assert(vertexStart >= 0);

	if (vertexCount <= 0)
		return;

	auto& frame = device->frames[device->frameIndex];
	assert(frame.is_recording);

	if (!MGVK_UpdateRenderPass(device, device->frame, frame.commandBuffer))
		return;

	auto topology = ToVkPrimitiveTopology(primitiveType);
	if (device->pipelineState.topology != topology)
	{
		device->pipelineStateDirty = true;
		device->pipelineState.topology = topology;
	}

	MGVK_UpdatePipeline(device, frame.commandBuffer, device->frame);

	vkCmdDraw(frame.commandBuffer, vertexCount, 1, vertexStart, 0);
}

void MGG_GraphicsDevice_DrawIndexed(MGG_GraphicsDevice* device, MGPrimitiveType primitiveType, mgint primitiveCount, mgint indexStart, mgint vertexStart)
{
	assert(device != nullptr);
	assert(primitiveCount >= 0);
	assert(indexStart >= 0);
	assert(vertexStart >= 0);

	if (primitiveCount <= 0)
		return;

	auto& frame = device->frames[device->frameIndex];
	assert(frame.is_recording);

	if (!MGVK_UpdateRenderPass(device, device->frame, frame.commandBuffer))
		return;

	auto topology = ToVkPrimitiveTopology(primitiveType);
	if (device->pipelineState.topology != topology)
	{
		device->pipelineStateDirty = true;
		device->pipelineState.topology = topology;
	}

	MGVK_UpdatePipeline(device, frame.commandBuffer, device->frame);

	auto indexBuffer = device->indexBuffer;
	assert(indexBuffer != nullptr);

	// TODO: Detect if we need to rebind the same index buffer?
	vkCmdBindIndexBuffer(frame.commandBuffer, indexBuffer->buffer, 0, device->indexBufferSize == MGIndexElementSize::SixteenBits ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32);

	auto indexCount = MGVK_GetIndexCount(primitiveType, primitiveCount);

	vkCmdDrawIndexed(frame.commandBuffer, indexCount, 1, indexStart, vertexStart, 0);
}

void MGG_GraphicsDevice_DrawIndexedInstanced(
	MGG_GraphicsDevice* device,
	MGPrimitiveType primitiveType,
	mgint primitiveCount,
	mgint indexStart,
	mgint vertexStart,
	mgint baseInstance,
	mgint instanceCount)
{
	assert(device != nullptr);
	assert(indexStart >= 0);
	assert(vertexStart >= 0);
	assert(baseInstance >= 0);
	assert(instanceCount > 0);

    if (primitiveCount <= 0 || instanceCount <= 0)
        return;

	auto& frame = device->frames[device->frameIndex];
	assert(frame.is_recording);

	if (!MGVK_UpdateRenderPass(device, device->frame, frame.commandBuffer))
		return;

	auto topology = ToVkPrimitiveTopology(primitiveType);
	if (device->pipelineState.topology != topology)
	{
		device->pipelineStateDirty = true;
		device->pipelineState.topology = topology;
	}

	MGVK_UpdatePipeline(device, frame.commandBuffer, device->frame);

	auto indexBuffer = device->indexBuffer;
	assert(indexBuffer != nullptr);
	vkCmdBindIndexBuffer(frame.commandBuffer, indexBuffer->buffer, 0, device->indexBufferSize == MGIndexElementSize::SixteenBits ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32);

	auto indexCount = MGVK_GetIndexCount(primitiveType, primitiveCount);

	vkCmdDrawIndexed(
		frame.commandBuffer,
		indexCount,
		instanceCount,
		indexStart,
		vertexStart,
		baseInstance);
}

inline mgint getMipScalar(mgint level, mgint value)
{
	value = value >> level;
	return value < 1 ? 1 : value;
}

inline mgint getMipScalar(mgint level, mgint value, mgint alignment)
{
	alignment -= 1;
	return ((value >> level) + alignment) & ~alignment;
}

uint32_t getVkFormatBlockAlignment(VkFormat format) {
	switch (format) {
		// BCn (DXT) Formats
	case VK_FORMAT_BC1_RGB_UNORM_BLOCK:
	case VK_FORMAT_BC1_RGB_SRGB_BLOCK:
	case VK_FORMAT_BC1_RGBA_UNORM_BLOCK:
	case VK_FORMAT_BC1_RGBA_SRGB_BLOCK:
	case VK_FORMAT_BC2_UNORM_BLOCK:
	case VK_FORMAT_BC2_SRGB_BLOCK:
	case VK_FORMAT_BC3_UNORM_BLOCK:
	case VK_FORMAT_BC3_SRGB_BLOCK:
	case VK_FORMAT_BC4_UNORM_BLOCK:
	case VK_FORMAT_BC4_SNORM_BLOCK:
	case VK_FORMAT_BC5_UNORM_BLOCK:
	case VK_FORMAT_BC5_SNORM_BLOCK:
	case VK_FORMAT_BC6H_UFLOAT_BLOCK:
	case VK_FORMAT_BC6H_SFLOAT_BLOCK:
	case VK_FORMAT_BC7_UNORM_BLOCK:
	case VK_FORMAT_BC7_SRGB_BLOCK:
		// ETC2/EAC Format
	case VK_FORMAT_ETC2_R8G8B8_UNORM_BLOCK:
	case VK_FORMAT_ETC2_R8G8B8_SRGB_BLOCK:
	case VK_FORMAT_ETC2_R8G8B8A1_UNORM_BLOCK:
	case VK_FORMAT_ETC2_R8G8B8A1_SRGB_BLOCK:
	case VK_FORMAT_ETC2_R8G8B8A8_UNORM_BLOCK:
	case VK_FORMAT_ETC2_R8G8B8A8_SRGB_BLOCK:
	case VK_FORMAT_EAC_R11_UNORM_BLOCK:
	case VK_FORMAT_EAC_R11_SNORM_BLOCK:
	case VK_FORMAT_EAC_R11G11_UNORM_BLOCK:
	case VK_FORMAT_EAC_R11G11_SNORM_BLOCK:
		// ASTC Format
	case VK_FORMAT_ASTC_4x4_UNORM_BLOCK:
	case VK_FORMAT_ASTC_4x4_SRGB_BLOCK:
		return 4;
	case VK_FORMAT_ASTC_5x5_UNORM_BLOCK:
	case VK_FORMAT_ASTC_5x5_SRGB_BLOCK:
		return 5;
	case VK_FORMAT_ASTC_6x6_UNORM_BLOCK:
	case VK_FORMAT_ASTC_6x6_SRGB_BLOCK:
		return 6;
	case VK_FORMAT_ASTC_8x8_UNORM_BLOCK:
	case VK_FORMAT_ASTC_8x8_SRGB_BLOCK:
		return 8;
	case VK_FORMAT_ASTC_10x10_UNORM_BLOCK:
	case VK_FORMAT_ASTC_10x10_SRGB_BLOCK:
		return 10;
	case VK_FORMAT_ASTC_12x12_UNORM_BLOCK:
	case VK_FORMAT_ASTC_12x12_SRGB_BLOCK:
		return 12;

	default:
		return 1;
	}
}

void MGG_GraphicsDevice_ResolveRenderTargets(MGG_GraphicsDevice* device)
{
	assert(device != nullptr);

    auto psoTargets = device->pipelineState.targets;
    if (!psoTargets)
        return;

	// We resolve MSAA and mips to the active command buffer.
	auto& frame = device->frames[device->frameIndex];
	bool endPass = true;

    for (int i = 0; i < psoTargets->set.numTargets; ++i)
    {
        MGG_Texture* renderTarget = psoTargets->set.targets[i];

        if (renderTarget == nullptr || renderTarget->isSwapchain)
            continue;

		// We should be recording if we're going to resolve mips here.
		assert(frame.is_recording);
		if (endPass)
		{
			MGVK_EndRenderPass(device, frame.commandBuffer);
			endPass = false;
		}

        if (renderTarget->info.mipLevels > 1)
        {
            VkImageMemoryBarrier barrier = {};
            barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
            barrier.image = renderTarget->image;
            barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            barrier.subresourceRange.baseArrayLayer = 0;
            barrier.subresourceRange.layerCount = renderTarget->info.arrayLayers;
            barrier.subresourceRange.levelCount = 1;

            int32_t mipWidth = renderTarget->info.extent.width;
            int32_t mipHeight = renderTarget->info.extent.height;

            for (uint32_t j = 1; j < renderTarget->info.mipLevels; j++)
            {
                barrier.subresourceRange.baseMipLevel = j - 1;

                barrier.oldLayout = (j == 1) ? renderTarget->layouts[0] : VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
                barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;

                VkPipelineStageFlags srcStage;
                if (j == 1)
                {
                    if (barrier.oldLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
                    {
                        barrier.srcAccessMask = 0;
                        srcStage =	VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                                    VK_PIPELINE_STAGE_VERTEX_SHADER_BIT;
                    }
                    else
                    {
                        barrier.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
                        srcStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
                    }
                }
                else
                {
                    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                    srcStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
                }
                barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;

                vkCmdPipelineBarrier(frame.commandBuffer,
                    srcStage,
                    VK_PIPELINE_STAGE_TRANSFER_BIT,
                    0, 0, nullptr, 0, nullptr, 1, &barrier);

                VkImageBlit blit = {};
                blit.srcOffsets[0] = {0, 0, 0};
                blit.srcOffsets[1] = {mipWidth, mipHeight, 1};
                blit.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
                blit.srcSubresource.mipLevel = j - 1;
                blit.srcSubresource.baseArrayLayer = 0;
                blit.srcSubresource.layerCount = renderTarget->info.arrayLayers;

                int32_t nextMipWidth = mipWidth > 1 ? mipWidth / 2 : 1;
                int32_t nextMipHeight = mipHeight > 1 ? mipHeight / 2 : 1;

                blit.dstOffsets[0] = {0, 0, 0};
                blit.dstOffsets[1] = {nextMipWidth, nextMipHeight, 1};
                blit.dstSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
                blit.dstSubresource.mipLevel = j;
                blit.dstSubresource.baseArrayLayer = 0;
                blit.dstSubresource.layerCount = renderTarget->info.arrayLayers;

                barrier.subresourceRange.baseMipLevel = j;
                barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
                barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
                barrier.srcAccessMask = 0;
                barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;

                vkCmdPipelineBarrier(frame.commandBuffer,
                    VK_PIPELINE_STAGE_TRANSFER_BIT,
                    VK_PIPELINE_STAGE_TRANSFER_BIT,
                    0, 0, nullptr, 0, nullptr, 1, &barrier);

                vkCmdBlitImage(frame.commandBuffer,
                    renderTarget->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                    renderTarget->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                    1, &blit,
                    VK_FILTER_LINEAR);

                barrier.subresourceRange.baseMipLevel = j - 1;
                barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
                barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                barrier.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
                barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;

                vkCmdPipelineBarrier(frame.commandBuffer,
                    VK_PIPELINE_STAGE_TRANSFER_BIT,
                    VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                    0, 0, nullptr, 0, nullptr, 1, &barrier);

                mipWidth = nextMipWidth;
                mipHeight = nextMipHeight;
            }

            barrier.subresourceRange.baseMipLevel = renderTarget->info.mipLevels - 1;
            barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;

            vkCmdPipelineBarrier(frame.commandBuffer,
                VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                0, 0, nullptr, 0, nullptr, 1, &barrier);

            renderTarget->layouts[0] = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        }
    }
}


void MGG_GraphicsDevice_GetBackBufferData(MGG_GraphicsDevice* device, mgint x, mgint y, mgint width, mgint height, void* data, mgint count, mgint dataBytes)
{
	assert(device != nullptr);
	assert(data != nullptr);
	assert(count > 0);
	assert(dataBytes > 0);

	auto& frame = device->frames[device->frameIndex];
	assert(frame.is_recording);

	MGVK_EndRenderPass(device, frame.commandBuffer);

	VK_CHECK_RESULT(vkEndCommandBuffer(frame.commandBuffer));

	VkPipelineStageFlags waitStages[] = { VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT };

	VkSubmitInfo flushSubmitInfo = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
	flushSubmitInfo.waitSemaphoreCount = 1;
	flushSubmitInfo.pWaitSemaphores = &frame.imageAcquiredSemaphore;
	flushSubmitInfo.commandBufferCount = 1;
	flushSubmitInfo.pCommandBuffers = &frame.commandBuffer;
	flushSubmitInfo.pWaitDstStageMask = waitStages;
	flushSubmitInfo.signalSemaphoreCount = 1;
	flushSubmitInfo.pSignalSemaphores = &device->swapchains[frame.image_index].renderCompleteSemaphore;

	VkFence flushFence;
	VkFenceCreateInfo fenceInfo = { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
	vkCreateFence(device->device, &fenceInfo, nullptr, &flushFence);
	VK_SET_OBJECT_NAME(device->device, flushFence, VK_OBJECT_TYPE_FENCE, "MGG_GraphicsDevice_GetBackBufferData::flushFence");

	{
		std::lock_guard lock(device->queueMutex);
		vkQueueSubmit(device->queue, 1, &flushSubmitInfo, flushFence);
	}
	vkWaitForFences(device->device, 1, &flushFence, VK_TRUE, UINT64_MAX);
	vkDestroyFence(device->device, flushFence, nullptr);

	auto srcImage = device->swapchains[frame.image_index].texture->image;

	MGG_Texture* tempRgbaTexture = MGG_Texture_Create(
		device,
		MGTextureType::_2D,
		MGSurfaceFormat::Color,
		width,
		height,
		1,
		1,
		1
	);
	VK_SET_OBJECT_NAME(device->device, tempRgbaTexture->image, VK_OBJECT_TYPE_IMAGE, "GetBackBufferData::tempRgbaImage");

	uint32_t bytesPerPixelOnGpu = 4;
	VkDeviceSize gpuBufferSize = (VkDeviceSize)width * height * bytesPerPixelOnGpu;
	VkBuffer dstBuffer;
	VmaAllocation dstBufferAllocation;
	VmaAllocationInfo dstAllocInfo = {};
	{
		VkBufferCreateInfo bufferInfo = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
		bufferInfo.size = gpuBufferSize;
		bufferInfo.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;

		VmaAllocationCreateInfo allocCreateInfo = {};
		allocCreateInfo.usage = VMA_MEMORY_USAGE_GPU_TO_CPU;
		allocCreateInfo.flags = VMA_ALLOCATION_CREATE_MAPPED_BIT;

		VK_CHECK_RESULT(vmaCreateBuffer(device->allocator, &bufferInfo, &allocCreateInfo, &dstBuffer, &dstBufferAllocation, &dstAllocInfo));
		VK_SET_OBJECT_NAME(device->device, dstBuffer, VK_OBJECT_TYPE_BUFFER, "MGG_GraphicsDevice_GetBackBufferData::dstBuffer");
	}

	VkCommandBuffer copyCmdBuffer = MGVK_BeginNewCommandBuffer(device);
	{
		MGVK_CmdTransitionImageLayout(copyCmdBuffer, srcImage, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
		MGVK_CmdTransitionImageLayout(copyCmdBuffer, tempRgbaTexture->image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);

		VkImageBlit imageBlitRegion = {};
		imageBlitRegion.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
		imageBlitRegion.srcSubresource.layerCount = 1;
		imageBlitRegion.srcOffsets[0] = { x, y, 0 };
		imageBlitRegion.srcOffsets[1] = { x + (int32_t)width, y + (int32_t)height, 1 };
		imageBlitRegion.dstSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
		imageBlitRegion.dstSubresource.layerCount = 1;
		imageBlitRegion.dstOffsets[0] = { 0, 0, 0 };
		imageBlitRegion.dstOffsets[1] = { (int32_t)width, (int32_t)height, 1 };
		vkCmdBlitImage(copyCmdBuffer, srcImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, tempRgbaTexture->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &imageBlitRegion, VK_FILTER_NEAREST);

		MGVK_CmdTransitionImageLayout(copyCmdBuffer, tempRgbaTexture->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
		MGVK_CmdTransitionImageLayout(copyCmdBuffer, srcImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_IMAGE_ASPECT_COLOR_BIT);

		VkBufferImageCopy copyRegion = {};
		copyRegion.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
		copyRegion.imageSubresource.layerCount = 1;
		copyRegion.imageOffset = { 0, 0, 0 };
		copyRegion.imageExtent = { (uint32_t)width, (uint32_t)height, 1 };
		vkCmdCopyImageToBuffer(copyCmdBuffer, tempRgbaTexture->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dstBuffer, 1, &copyRegion);
	}

    MGVK_ExecuteAndFreeCommandBuffer(device, copyCmdBuffer);

	vmaInvalidateAllocation(device->allocator, dstBufferAllocation, 0, VK_WHOLE_SIZE);
	assert(dstAllocInfo.pMappedData != nullptr);

	size_t bytesToCopy = (size_t)count * dataBytes;
	if (bytesToCopy > gpuBufferSize)
	{
		bytesToCopy = gpuBufferSize;
	}

	memcpy(data, dstAllocInfo.pMappedData, bytesToCopy);

	vmaDestroyBuffer(device->allocator, dstBuffer, dstBufferAllocation);
	vkDestroyImageView(device->device, tempRgbaTexture->view, nullptr);
	vmaDestroyImage(device->allocator, tempRgbaTexture->image, tempRgbaTexture->allocation);
	delete tempRgbaTexture;

	MGVK_BeginCommandBuffer(frame.commandBuffer);
	device->renderTargetDirty = true;
}

static VkBlendFactor ToVkBlendFactor(MGBlend mode)
{
	switch (mode)
	{
	case MGBlend::One:
		return VK_BLEND_FACTOR_ONE;
	case MGBlend::Zero:
		return VK_BLEND_FACTOR_ZERO;
	case MGBlend::SourceColor:
		return VK_BLEND_FACTOR_SRC_COLOR;
	case MGBlend::InverseSourceColor:
		return VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR;
	case MGBlend::SourceAlpha:
		return VK_BLEND_FACTOR_SRC_ALPHA;
	case MGBlend::InverseSourceAlpha:
		return VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
	case MGBlend::DestinationColor:
		return VK_BLEND_FACTOR_DST_COLOR;
	case MGBlend::InverseDestinationColor:
		return VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR;
	case MGBlend::DestinationAlpha:
		return VK_BLEND_FACTOR_DST_ALPHA;
	case MGBlend::InverseDestinationAlpha:
		return VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA;
	case MGBlend::BlendFactor:
		return VK_BLEND_FACTOR_CONSTANT_COLOR;
	case MGBlend::InverseBlendFactor:
		return VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_COLOR;
	case MGBlend::SourceAlphaSaturation:
		return VK_BLEND_FACTOR_SRC_ALPHA_SATURATE;
	default:
		assert(0);
	}
}

static VkBlendOp ToVkBlendOp(MGBlendFunction func)
{
	switch (func)
	{
	case MGBlendFunction::Add:
		return VK_BLEND_OP_ADD;
	case MGBlendFunction::Subtract:
		return VK_BLEND_OP_SUBTRACT;
	case MGBlendFunction::ReverseSubtract:
		return VK_BLEND_OP_REVERSE_SUBTRACT;
	case MGBlendFunction::Min:
		return VK_BLEND_OP_MIN;
	case MGBlendFunction::Max:
		return VK_BLEND_OP_MAX;
	default:
		assert(0);
	}
}

static void MGVK_SetBlendState(MGG_BlendState_Info* info, VkPipelineColorBlendAttachmentState* blend)
{
	if ((int)info->colorWriteChannels & (int)MGColorWriteChannels::Red)
		blend->colorWriteMask |= VK_COLOR_COMPONENT_R_BIT;
	if ((int)info->colorWriteChannels & (int)MGColorWriteChannels::Green)
		blend->colorWriteMask |= VK_COLOR_COMPONENT_G_BIT;
	if ((int)info->colorWriteChannels & (int)MGColorWriteChannels::Blue)
		blend->colorWriteMask |= VK_COLOR_COMPONENT_B_BIT;
	if ((int)info->colorWriteChannels & (int)MGColorWriteChannels::Alpha)
		blend->colorWriteMask |= VK_COLOR_COMPONENT_A_BIT;

	blend->blendEnable = !(info->colorSourceBlend == MGBlend::One &&
		info->colorDestBlend == MGBlend::Zero &&
		info->alphaSourceBlend == MGBlend::One &&
		info->alphaDestBlend == MGBlend::Zero);

	blend->srcColorBlendFactor = ToVkBlendFactor(info->colorSourceBlend);
	blend->dstColorBlendFactor = ToVkBlendFactor(info->colorDestBlend);
	blend->colorBlendOp = ToVkBlendOp(info->colorBlendFunc);
	blend->srcAlphaBlendFactor = ToVkBlendFactor(info->alphaSourceBlend);
	blend->dstAlphaBlendFactor = ToVkBlendFactor(info->alphaDestBlend);
	blend->alphaBlendOp = ToVkBlendOp(info->alphaBlendFunc);
}

MGG_BlendState* MGG_BlendState_Create(MGG_GraphicsDevice* device, MGG_BlendState_Info* infos)
{
	assert(device != nullptr);
	assert(infos != nullptr);

	// First check the cache.
	uint32_t hash = MG_ComputeHash((mgbyte*)infos, sizeof(MGG_BlendState_Info) * 4);
	MGG_BlendState* cached = device->blendStates[hash];
	if (cached)
	{
		cached->refs++;
		return cached;
	}

	auto state = new MGG_BlendState();
	memset(state, 0, sizeof(MGG_BlendState));

	auto attachments = state->attachments;
	MGVK_SetBlendState(infos + 0, attachments + 0);
	MGVK_SetBlendState(infos + 1, attachments + 1);
	MGVK_SetBlendState(infos + 2, attachments + 2);
	MGVK_SetBlendState(infos + 3, attachments + 3);

	auto& blend = state->info;
	blend.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
	blend.logicOpEnable = VK_FALSE;
	blend.logicOp = VK_LOGIC_OP_COPY;
	blend.flags = 0; // Reserved for future use.
	blend.pAttachments = state->attachments;
	blend.attachmentCount = 4;

	state->refs = 1;
	state->hash = hash;

	device->blendStates[hash] = state;

	return state;

}

void MGG_BlendState_Destroy(MGG_GraphicsDevice* device, MGG_BlendState* state)
{
	assert(device != nullptr);
	assert(state != nullptr);

	if (!state)
		return;

	// Release the reference.
	state->refs--;
	if (state->refs > 0)
		return;

	// Queue the state for later destruction.
	device->destroyBlendStates.push(state);
	device->blendStates.erase(state->hash);
}

static VkCompareOp ToVkCompareOp(MGCompareFunction func)
{
	switch (func)
	{
	case MGCompareFunction::Always:
		return VK_COMPARE_OP_ALWAYS;
	case MGCompareFunction::Never:
		return VK_COMPARE_OP_NEVER;
	case MGCompareFunction::Less:
		return VK_COMPARE_OP_LESS;
	case MGCompareFunction::LessEqual:
		return VK_COMPARE_OP_LESS_OR_EQUAL;
	case MGCompareFunction::Equal:
		return VK_COMPARE_OP_EQUAL;
	case MGCompareFunction::GreaterEqual:
		return VK_COMPARE_OP_GREATER_OR_EQUAL;
	case MGCompareFunction::Greater:
		return VK_COMPARE_OP_GREATER;
	case MGCompareFunction::NotEqual:
		return VK_COMPARE_OP_NOT_EQUAL;
	default:
		assert(0);
	}
}

static VkStencilOp ToVkStencilOp(MGStencilOperation op)
{
	switch (op)
	{
	case MGStencilOperation::Keep:
		return VK_STENCIL_OP_KEEP;
	case MGStencilOperation::Zero:
		return VK_STENCIL_OP_ZERO;
	case MGStencilOperation::Replace:
		return VK_STENCIL_OP_REPLACE;
	case MGStencilOperation::Increment:
		return VK_STENCIL_OP_INCREMENT_AND_WRAP;
	case MGStencilOperation::Decrement:
		return VK_STENCIL_OP_DECREMENT_AND_WRAP;
	case MGStencilOperation::IncrementSaturation:
		return VK_STENCIL_OP_INCREMENT_AND_CLAMP;
	case MGStencilOperation::DecrementSaturation:
		return VK_STENCIL_OP_DECREMENT_AND_CLAMP;
	case MGStencilOperation::Invert:
		return VK_STENCIL_OP_INVERT;
	default:
		assert(0);
	}
}

MGG_DepthStencilState* MGG_DepthStencilState_Create(MGG_GraphicsDevice* device, MGG_DepthStencilState_Info* info)
{
	assert(device != nullptr);
	assert(info != nullptr);

	// First check the cache.
	uint32_t hash = MG_ComputeHash((mgbyte*)info, sizeof(MGG_DepthStencilState_Info));
	MGG_DepthStencilState* cached = device->depthStencilStates[hash];
	if (cached)
	{
		cached->refs++;
		return cached;
	}

	auto state = new MGG_DepthStencilState();
	memset(state, 0, sizeof(MGG_DepthStencilState));

	auto& depth = state->info;
	depth.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
	depth.flags = 0; // Reserved for future use.
	depth.depthTestEnable = info->depthBufferEnable;
	depth.depthWriteEnable = info->depthBufferWriteEnable;
	depth.depthCompareOp = ToVkCompareOp(info->depthBufferFunction);
	depth.depthBoundsTestEnable = VK_FALSE; // VK_TRUE;
	depth.stencilTestEnable = info->stencilEnable;
	depth.front.failOp = ToVkStencilOp(info->stencilFail);
	depth.front.passOp = ToVkStencilOp(info->stencilPass);
	depth.front.depthFailOp = ToVkStencilOp(info->stencilDepthBufferFail);
	depth.front.compareOp = ToVkCompareOp(info->stencilFunction);
	depth.front.compareMask = info->stencilMask;
	depth.front.writeMask = info->stencilWriteMask;
	depth.front.reference = info->referenceStencil;
	if (info->twoSidedStencilMode)
	{
		depth.back.failOp = ToVkStencilOp(info->counterClockwiseStencilFail);
		depth.back.passOp = ToVkStencilOp(info->counterClockwiseStencilPass);
		depth.back.depthFailOp = ToVkStencilOp(info->counterClockwiseStencilDepthBufferFail);
		depth.back.compareOp = ToVkCompareOp(info->counterClockwiseStencilFunction);
		depth.back.compareMask = info->stencilMask;
		depth.back.writeMask = info->stencilWriteMask;
		depth.back.reference = info->referenceStencil;
	}
	else
	{
		depth.back = depth.front;
	}

	depth.minDepthBounds = 0.0f;
	depth.maxDepthBounds = 1.0f;

	state->refs = 1;
	state->hash = hash;
	device->depthStencilStates[hash] = state;

	return state;
}

void MGG_DepthStencilState_Destroy(MGG_GraphicsDevice* device, MGG_DepthStencilState* state)
{
	assert(device != nullptr);
	assert(state != nullptr);

	if (!state)
		return;

	// Release the reference.
	state->refs--;
	if (state->refs > 0)
		return;

	// Queue the state for later destruction.
	device->destroyDepthStencilStates.push(state);
	device->depthStencilStates.erase(state->hash);
}

static VkPolygonMode ToVkPolygonMode(MGFillMode mode)
{
	switch (mode)
	{
	case MGFillMode::Solid:
		return VK_POLYGON_MODE_FILL;
	case MGFillMode::WireFrame:
		return VK_POLYGON_MODE_LINE;
	default:
		assert(0);
	}
}

static VkCullModeFlags ToVkCullModeFlags(MGCullMode mode)
{
	switch (mode)
	{
	case MGCullMode::None:
		return VK_CULL_MODE_NONE;
	case MGCullMode::CullClockwiseFace:
		return VK_CULL_MODE_FRONT_BIT;
	case MGCullMode::CullCounterClockwiseFace:
		return VK_CULL_MODE_BACK_BIT;
	default:
		assert(0);
	}
}


MGG_RasterizerState* MGG_RasterizerState_Create(MGG_GraphicsDevice* device, MGG_RasterizerState_Info* info)
{
	assert(device != nullptr);
	assert(info != nullptr);

	// First check the cache.
	uint32_t hash = MG_ComputeHash((mgbyte*)info, sizeof(MGG_RasterizerState_Info));
	MGG_RasterizerState* cached = device->rasterizerStates[hash];
	if (cached)
	{
		cached->refs++;
		return cached;
	}

	auto state = new MGG_RasterizerState();
	memset(state, 0, sizeof(MGG_RasterizerState));

	auto& rasterizer = state->info;
	rasterizer.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
	rasterizer.flags = 0; // Reserved for future use.
	rasterizer.depthClampEnable = !info->depthClipEnable;
	rasterizer.rasterizerDiscardEnable = VK_FALSE;
	rasterizer.polygonMode = ToVkPolygonMode(info->fillMode);
	rasterizer.cullMode = ToVkCullModeFlags(info->cullMode);
	rasterizer.frontFace = VK_FRONT_FACE_CLOCKWISE;
	rasterizer.depthBiasEnable = info->depthBias != 0;
	rasterizer.depthBiasConstantFactor = info->depthBias * ((1 << 24) - 1);
	rasterizer.depthBiasClamp = 0.0f;
	rasterizer.depthBiasSlopeFactor = info->slopeScaleDepthBias;
	rasterizer.lineWidth = 1.0f;

	// These don't fit this structure, so we
	// need to hold them for later.
	state->scissorTestEnable = info->scissorTestEnable;
	state->multiSampleAntiAlias = info->multiSampleAntiAlias;

	state->refs = 1;
	state->hash = hash;
	device->rasterizerStates[hash] = state;

	return state;
}

void MGG_RasterizerState_Destroy(MGG_GraphicsDevice* device, MGG_RasterizerState* state)
{
	assert(device != nullptr);
	assert(state != nullptr);

	if (!state)
		return;

	// Release the reference.
	state->refs--;
	if (state->refs > 0)
		return;

	// Queue the state for later destruction.
	device->destroyRasterizerStates.push(state);
	device->rasterizerStates.erase(state->hash);
}

static VkSamplerAddressMode ToVkSamplerAddressMode(MGTextureAddressMode mode)
{
	switch (mode)
	{
	case MGTextureAddressMode::Wrap:
		return VK_SAMPLER_ADDRESS_MODE_REPEAT;
	case MGTextureAddressMode::Clamp:
		return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
	case MGTextureAddressMode::Mirror:
		return VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;
	case MGTextureAddressMode::Border:
		return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
	default:
		assert(0);
	}
}

MGG_SamplerState* MGG_SamplerState_Create(MGG_GraphicsDevice* device, MGG_SamplerState_Info* info)
{
	assert(device != nullptr);
	assert(info != nullptr);

	// TODO: Why isn't this reference counted?

	auto state = new MGG_SamplerState();
	state->info = *info; // For debugging

	bool isComparison = info->FilterMode == MGTextureFilterMode::Comparison;

	VkSamplerCreateInfo samplerInfo = { VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
	samplerInfo.addressModeU = ToVkSamplerAddressMode(info->AddressU);
	samplerInfo.addressModeV = ToVkSamplerAddressMode(info->AddressV);
	samplerInfo.addressModeW = ToVkSamplerAddressMode(info->AddressW);
	samplerInfo.anisotropyEnable =	info->Filter == MGTextureFilter::Anisotropic &&
									device->deviceFeatures.samplerAnisotropy == VK_TRUE;
	samplerInfo.maxAnisotropy = info->MaximumAnisotropy;
	samplerInfo.unnormalizedCoordinates = VK_FALSE;
	samplerInfo.compareEnable = isComparison ? VK_TRUE : VK_FALSE;
	samplerInfo.compareOp = isComparison ? ToVkCompareOp(info->ComparisonFunction) : VK_COMPARE_OP_NEVER;
	samplerInfo.mipLodBias = info->MipMapLevelOfDetailBias;
	samplerInfo.minLod = info->MaxMipLevel;
	samplerInfo.maxLod = VK_LOD_CLAMP_NONE;

	VkSamplerCustomBorderColorCreateInfoEXT bcolor = {};

	// TODO: What about the FLOAT color cases?
	if (info->BorderColor == 0x00000000)
		samplerInfo.borderColor = VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;
	else if (info->BorderColor == 0xFF000000)
		samplerInfo.borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK;
	else if (info->BorderColor == 0xFFFFFFFF)
		samplerInfo.borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE;
	else
	{
		if (!device->customBorderColorSupported)
		{
			samplerInfo.borderColor = VK_BORDER_COLOR_INT_TRANSPARENT_BLACK;
		}
		else
		{
			samplerInfo.borderColor = VK_BORDER_COLOR_FLOAT_CUSTOM_EXT;
			bcolor.sType = VK_STRUCTURE_TYPE_SAMPLER_CUSTOM_BORDER_COLOR_CREATE_INFO_EXT;

			// RGBA
			bcolor.format = VK_FORMAT_UNDEFINED;
			bcolor.customBorderColor.float32[0] = ((info->BorderColor >> 0) & 0xFF) / 255.0f;
			bcolor.customBorderColor.float32[1] = ((info->BorderColor >> 8) & 0xFF) / 255.0f;
			bcolor.customBorderColor.float32[2] = ((info->BorderColor >> 16) & 0xFF) / 255.0f;
			bcolor.customBorderColor.float32[3] = ((info->BorderColor >> 24) & 0xFF) / 255.0f;

			samplerInfo.pNext = &bcolor;
		}
	}

	switch (info->Filter)
	{
	case MGTextureFilter::Anisotropic:
	case MGTextureFilter::Linear:
		samplerInfo.minFilter = VK_FILTER_LINEAR;
		samplerInfo.magFilter = VK_FILTER_LINEAR;
		samplerInfo.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
		break;
	case MGTextureFilter::LinearMipPoint:
		samplerInfo.minFilter = VK_FILTER_LINEAR;
		samplerInfo.magFilter = VK_FILTER_LINEAR;
		samplerInfo.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
		break;
	case MGTextureFilter::Point:
		samplerInfo.minFilter = VK_FILTER_NEAREST;
		samplerInfo.magFilter = VK_FILTER_NEAREST;
		samplerInfo.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
		break;
	case MGTextureFilter::PointMipLinear:
		samplerInfo.minFilter = VK_FILTER_NEAREST;
		samplerInfo.magFilter = VK_FILTER_NEAREST;
		samplerInfo.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
		break;
	case MGTextureFilter::MinLinearMagPointMipLinear:
		samplerInfo.minFilter = VK_FILTER_LINEAR;
		samplerInfo.magFilter = VK_FILTER_NEAREST;
		samplerInfo.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
		break;
	case MGTextureFilter::MinLinearMagPointMipPoint:
		samplerInfo.minFilter = VK_FILTER_LINEAR;
		samplerInfo.magFilter = VK_FILTER_NEAREST;
		samplerInfo.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
		break;
	case MGTextureFilter::MinPointMagLinearMipLinear:
		samplerInfo.minFilter = VK_FILTER_NEAREST;
		samplerInfo.magFilter = VK_FILTER_LINEAR;
		samplerInfo.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
		break;
	case MGTextureFilter::MinPointMagLinearMipPoint:
		samplerInfo.minFilter = VK_FILTER_NEAREST;
		samplerInfo.magFilter = VK_FILTER_LINEAR;
		samplerInfo.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
		break;
	default:
		assert(0);
	}

	VkResult res = vkCreateSampler(device->device, &samplerInfo, nullptr, &state->sampler);
	VK_CHECK_RESULT(res);

	state->id = ++device->currentSamplerId;
	VK_SET_OBJECT_NAME(device->device, state->sampler, VK_OBJECT_TYPE_SAMPLER, "MGG_SamplerState.sampler (id: %llu)", state->id);

	return state;
}

void MGG_SamplerState_Destroy(MGG_GraphicsDevice* device, MGG_SamplerState* state)
{
	assert(device != nullptr);
	assert(state != nullptr);

	if (!state)
		return;

	device->destroySamplers.push(state);
}

static MGG_Buffer* MGVK_BufferDiscard(MGG_GraphicsDevice* device, MGG_Buffer* buffer)
{
	// Get the info we need to find/allocate a new buffer.
	auto dataSize = buffer->dataSize;
	auto type = buffer->type;

	// Discard the current buffer.
	assert(buffer->next == nullptr);
	buffer->next = device->discarded;
	device->discarded = buffer;
	buffer = nullptr;

	// Search for the best fit from the free list.
	MGG_Buffer** curr = &device->free;
	MGG_Buffer** best = nullptr;
	while (*curr != nullptr)
	{
		if ((*curr)->type == type)
		{
			auto currSize = (*curr)->actualSize;

			if (currSize >= dataSize)
			{
				if (best == nullptr || (*best)->actualSize > currSize)
				{
					best = curr;
					if (currSize == dataSize)
						break;
				}
			}
		}

		curr = &(*curr)->next;
	}

	// Did we find a match?
	if (best != nullptr)
	{
		buffer = *best;
		*best = buffer->next;
		buffer->next = nullptr;
		buffer->dataSize = dataSize;
		//buffer->dirtyMin = 0;
		//buffer->dirtyMax = 0;
		return buffer;
	}

	// We didn't find a match, so allocate a new one.
	auto dynamic = type == MGBufferType::Constant;
	buffer = MGG_Buffer_Create(device, type, dynamic, dataSize);

	return buffer;
}

static MGG_Buffer* MGVK_Buffer_Create(MGG_GraphicsDevice* device, MGBufferType type, mgint sizeInBytes, bool no_push)
{
	assert(device != nullptr);

	auto buffer = new MGG_Buffer();
	memset(buffer, 0, sizeof(MGG_Buffer));

	buffer->actualSize = buffer->dataSize = sizeInBytes;
	buffer->type = type;

	if (type == MGBufferType::Constant && !no_push)
	{
		// Uniform buffers never use real buffers.  We just
		// keep the data in system memory until it is time to render.
		buffer->push = new mgbyte[sizeInBytes];
	}
	else
	{
		VkBufferUsageFlags usage;
		switch (type)
		{
		case MGBufferType::Index:
			usage = VK_BUFFER_USAGE_INDEX_BUFFER_BIT;
			break;
		case MGBufferType::Vertex:
			usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
			break;
		case MGBufferType::Constant:
			usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
			break;
		default:
			assert(0);
		}

		MGVK_BufferCreate(device, sizeInBytes, usage, VMA_MEMORY_USAGE_CPU_TO_GPU, buffer);

		// TODO: We could lazy map on first write/read... then
		// unmap it if we haven't accessed it in a while.  This
		// should reduce the CPU memory we have in use for
		// generally static buffers.  Maybe the dynamic buffer
		// hint would be useful for this?

		// Mapping buffers takes a good amount of time, so
		// just keep the buffer mapped the whole time and
		// use flush/invalidate to syncronize as needed.
		auto res = vmaMapMemory(device->allocator, buffer->allocation, (void**)&buffer->mapped);
		VK_CHECK_RESULT(res);
	}

	device->all_buffers.push_back(buffer);

	return buffer;
}

MGG_Buffer* MGG_Buffer_Create(MGG_GraphicsDevice* device, MGBufferType type, mgbool dynamic, mgint sizeInBytes)
{
	return MGVK_Buffer_Create(device, type, sizeInBytes, !dynamic);
}

static void MGVK_BufferCopyAndFlush(MGG_GraphicsDevice* device, MGG_Buffer* buffer, int destOffset, mgbyte* data, int dataBytes)
{
	assert(device);
	assert(buffer);
	assert(destOffset < buffer->dataSize);
	assert(destOffset + dataBytes <= buffer->dataSize);

	memcpy(buffer->mapped + destOffset, data, dataBytes);
	buffer->dirty = false;
}

static void MGVK_BufferCopyAndFlush(MGG_GraphicsDevice* device, MGG_Buffer* buffer, int destOffset, mgbyte* data, mgint dataCount, mgint dataBytes, mgint dataStride)
{
	assert(device);
	assert(buffer);
	assert(destOffset < buffer->dataSize);
	assert(dataStride >= dataBytes);
	assert(destOffset + dataCount * dataStride + dataBytes - dataStride <= buffer->dataSize);

	mgbyte* dest_ptr = buffer->mapped + destOffset;

	if (dataStride == dataBytes)
	{
		memcpy(dest_ptr, data, dataCount * dataBytes);
	}
	else
	{
		for (mgint i = 0; i < dataCount; ++i)
		{
			memcpy(dest_ptr + i * dataStride,
				   data + i * dataBytes,
				   dataBytes);
		}
	}

	buffer->dirty = false;
}

void MGG_Buffer_Destroy(MGG_GraphicsDevice* device, MGG_Buffer* buffer)
{
	assert(device != nullptr);
	assert(buffer != nullptr);

	if (!buffer)
		return;

	mg_remove(device->all_buffers, buffer);

	// Push buffers can be freed immediately.
	if (buffer->push)
	{
		delete [] buffer->push;
		delete buffer;
		return;
	}

	// Safe to unmap it now.
	if (buffer->mapped)
		vmaUnmapMemory(device->allocator, buffer->allocation);

	// Queue the buffer for later destruction.
	device->destroyBuffers.push(buffer);
}


void MGG_Buffer_SetData(MGG_GraphicsDevice* device, MGG_Buffer*& buffer, mgint offset, mgbyte* data, mgint elementCount, mgint vertexStride, mgint elementSizeInBytes, mgbool discard)
{
	assert(device != nullptr);
	assert(buffer != nullptr);
	assert(data != nullptr);
	assert(offset >= 0);
	assert(elementCount > 0);
	assert(vertexStride > 0);
	assert(elementSizeInBytes > 0);

	buffer->dirty = true;

	// If this is a push buffer we don't need to
	// do anything other than copy over the content.
	// We can safely ignore the discard.
	if (buffer->push)
	{
		if (elementSizeInBytes == vertexStride)
		{
			memcpy(buffer->push + offset, data, elementCount * elementSizeInBytes);
		}
		else
		{
			for (mgint i = 0; i < elementCount; ++i)
			{
				memcpy(buffer->push + offset + i * vertexStride,
					   data + i * elementSizeInBytes,
					   elementSizeInBytes);
			}
		}
		return;
	}

	// TODO: Force discard here if we find we're
	// copying over data still in use.  See NX.

	if (discard)
	{
		auto last = buffer;

		buffer = MGVK_BufferDiscard(device, buffer);

		// Fix any active mapping of the buffer that
		// was just discarded for another.

		switch (buffer->type)
		{
		case MGBufferType::Constant:
			for (int i=0; i < (int)MGShaderStage::Count; i++)
			{
				if (device->uniforms[i] == last)
				{
					device->uniforms[i] = buffer;
					device->uniformsDirty |= 1 << (int)i;
				}
			}
			break;

		case MGBufferType::Vertex:
			for (int i = 0; i < 8; i++)
			{
				if (device->vertexBuffers[i] == last)
				{
					device->vertexBuffers[i] = buffer;
					device->vertexBuffersDirty |= 1 << i;
				}
			}
			break;

		case MGBufferType::Index:
			if (device->indexBuffer == last)
				device->indexBuffer = buffer;
			break;
		}
	}

	// Do the copy and flush.
	MGVK_BufferCopyAndFlush(device, buffer, offset, data, elementCount, elementSizeInBytes, vertexStride);
}

void MGG_Buffer_GetData(MGG_GraphicsDevice* device, MGG_Buffer* buffer, mgint offset, mgbyte* data, mgint dataCount, mgint dataBytes, mgint dataStride)
{
    assert(device != nullptr);
    assert(buffer != nullptr);
    assert(data != nullptr);
    assert(dataCount > 0);
    assert(dataBytes > 0);
    assert(dataStride > 0);

    // Note: Reading back from mapped memory is VERY slow and
    // there are not good optimizations that don't involve CPU
    // side caching or GPU readback which has latency.

    mgbyte* src_ptr = buffer->push ? buffer->push : buffer->mapped;
    src_ptr += offset;

    if (dataStride == dataBytes)
    {
        memcpy(data, src_ptr, dataCount * dataBytes);
    }
    else
    {
        auto bytesToCopy = dataBytes < dataStride ? dataBytes : dataStride;
        for (mgint i = 0; i < dataCount; ++i)
        {
            memcpy(data, src_ptr, bytesToCopy);
            data += dataBytes;
            src_ptr += dataStride;
        }
    }
}

MGG_Texture* MGG_Texture_Create(
	MGG_GraphicsDevice* device,
	MGTextureType type,
	MGSurfaceFormat format,
	mgint width,
	mgint height,
	mgint depth,
	mgint mipmaps,
	mgint slices)
{
	assert(device != nullptr);

	assert(width > 0);
	assert(height > 0);
	assert(depth > 0);
	assert(mipmaps > 0);
	assert(slices > 0);
	assert(type != MGTextureType::Cube || (slices % 6) == 0);

	auto texture = new MGG_Texture();
	texture->type = type;
	texture->format = format;
	texture->id = ++device->currentTextureId;

	VkImageCreateInfo& create_info = texture->info;
	create_info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
	create_info.imageType = ToVkImageType(type);
	create_info.flags = ToVkImageCreateFlags(type);

	create_info.format = ToVkFormat(format);
	create_info.extent.width = width;
	create_info.extent.height = height;
	create_info.extent.depth = depth;
	create_info.mipLevels = mipmaps;
	create_info.arrayLayers = slices;
	create_info.samples = VK_SAMPLE_COUNT_1_BIT;
	create_info.tiling = VK_IMAGE_TILING_OPTIMAL;
	create_info.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
	create_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
	create_info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

	mggCreateImage(device, &create_info, texture);
	VK_SET_OBJECT_NAME(device->device, texture->image, VK_OBJECT_TYPE_IMAGE, "MGG_Texture.image (id: %llu)", texture->id);

	texture->view = CreateImageView(device, texture, mipmaps);
	VK_SET_OBJECT_NAME(device->device, texture->view, VK_OBJECT_TYPE_IMAGE_VIEW, "MGG_Texture.view (id: %llu)", texture->id);

	device->all_textures.push_back(texture);

	// Start the texture in optimal layout mode.
	texture->optimal_layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

	VkCommandBuffer cmd;
	{
		std::lock_guard lock(device->transferMutex);

		cmd = MGVK_BeginNewCommandBuffer(device, device->transferPool);
		MGVK_CmdTransitionImageLayout(cmd, texture->image,
			VK_IMAGE_LAYOUT_UNDEFINED, texture->optimal_layout,
			VK_IMAGE_ASPECT_COLOR_BIT, 0, mipmaps, 0, slices);

		MGVK_ExecuteAndFreeCommandBuffer(device, cmd, device->transferPool);
	}
	for (int i = 0; i < mipmaps; i++)
		texture->layouts[i] = texture->optimal_layout;

	return texture;
}

MGG_Texture* MGG_RenderTarget_Create(
	MGG_GraphicsDevice* device,
	MGTextureType type,
	MGSurfaceFormat format,
	mgint width,
	mgint height,
	mgint depth,
	mgint mipmaps,
	mgint slices,
	MGDepthFormat depthFormat,
	mgint multiSampleCount,
	MGRenderTargetUsage usage)
{
	assert(device != nullptr);

	assert(width > 0);
	assert(height > 0);
	assert(depth > 0);
	assert(mipmaps > 0);
	assert(slices > 0);
	assert(type != MGTextureType::Cube || (slices % 6) == 0);

	auto texture = new MGG_Texture();
	texture->isTarget = true;
	texture->type = type;
	texture->format = format;
	texture->id = ++device->currentTextureId;

	texture->depthFormat = depthFormat;
	texture->multiSampleCount = multiSampleCount;
	texture->usage = usage;

	{
		VkImageCreateInfo& create_info = texture->info;
		create_info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
		create_info.imageType = ToVkImageType(type);
		create_info.flags = ToVkImageCreateFlags(type);
		create_info.format = ToVkFormat(format);
		create_info.extent.width = width;
		create_info.extent.height = height;
		create_info.extent.depth = depth;
		create_info.mipLevels = mipmaps;
		create_info.arrayLayers = slices;
        create_info.samples = VK_SAMPLE_COUNT_1_BIT;
		create_info.tiling = VK_IMAGE_TILING_OPTIMAL;
		create_info.usage = VK_IMAGE_USAGE_SAMPLED_BIT |
                        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                        VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                        VK_IMAGE_USAGE_TRANSFER_DST_BIT;
		create_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
		create_info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

		VkImageLayout startLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
		mggCreateImage(device, &create_info, texture);
		VK_SET_OBJECT_NAME(device->device, texture->image, VK_OBJECT_TYPE_IMAGE, "MGG_Texture.image (RenderTarget id: %llu)", texture->id);

		texture->view = CreateImageView(device, texture, create_info.mipLevels);
		VK_SET_OBJECT_NAME(device->device, texture->view, VK_OBJECT_TYPE_IMAGE_VIEW, "MGG_Texture.view (RenderTarget id: %llu)", texture->id);

		if (multiSampleCount > 1)
		{
			auto ms_create_info = create_info;
			ms_create_info.samples = ToVkSampleCount(multiSampleCount);
			ms_create_info.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
			VmaAllocationCreateInfo allocInfo = {};
			allocInfo.usage = VMA_MEMORY_USAGE_GPU_ONLY;
			VkResult res = vmaCreateImage(device->allocator, &ms_create_info, &allocInfo,
				&texture->msImage, &texture->msAllocation, nullptr);
			VK_CHECK_RESULT(res);
			VK_SET_OBJECT_NAME(device->device, texture->msImage, VK_OBJECT_TYPE_IMAGE,
				"MGG_Texture.msImage (RenderTarget id: %llu)", texture->id);

			VkImageViewCreateInfo image_view_create_info = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
			image_view_create_info.image = texture->image;
			image_view_create_info.viewType = ToVkImageViewType(texture->type);
			image_view_create_info.format = texture->info.format;
			image_view_create_info.subresourceRange.aspectMask = DetermineAspectMask(texture->info.format);
			image_view_create_info.subresourceRange.baseMipLevel = 0;
			image_view_create_info.subresourceRange.levelCount = 1;
			image_view_create_info.subresourceRange.baseArrayLayer = 0;
			image_view_create_info.subresourceRange.layerCount = texture->info.arrayLayers;

			res = vkCreateImageView(device->device, &image_view_create_info, NULL, &texture->resolve_view);
			VK_CHECK_RESULT(res);
			VK_SET_OBJECT_NAME(device->device, texture->resolve_view, VK_OBJECT_TYPE_IMAGE_VIEW,
				"MGG_Texture.resolve_view (RenderTarget id: %llu)", texture->id);

		}

		texture->target_view = CreateImageView(device, texture, create_info.mipLevels);
		VK_SET_OBJECT_NAME(device->device, texture->target_view, VK_OBJECT_TYPE_IMAGE_VIEW, "MGG_Texture.target_view (RenderTarget id: %llu)", texture->id);

		{
			std::lock_guard lock(device->transferMutex);

			VkCommandBuffer cmd = MGVK_BeginNewCommandBuffer(device, device->transferPool);
			MGVK_CmdTransitionImageLayout(
				cmd,
				texture->image,
				VK_IMAGE_LAYOUT_UNDEFINED,
				startLayout,
				DetermineAspectMask(create_info.format),
				0,
				mipmaps,
				0,
				slices
			);

			MGVK_ExecuteAndFreeCommandBuffer(device, cmd, device->transferPool);
		}

		for (int i = 0; i < mipmaps; i++)
			texture->layouts[i] = startLayout;
		texture->optimal_layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
	}

	if (depthFormat != MGDepthFormat::None)
	{
        texture->depthTexture = CreateDepthTexture(device, ToVkFormat(depthFormat), width, height, multiSampleCount);
		VK_SET_OBJECT_NAME(device->device, texture->depthTexture->image, VK_OBJECT_TYPE_IMAGE, "MGG_Texture.depthTexture.image (for RT id: %llu)", texture->id);
		texture->depthTexture->target_view = CreateImageView(device, texture->depthTexture, 1);
		VK_SET_OBJECT_NAME(device->device, texture->depthTexture->target_view, VK_OBJECT_TYPE_IMAGE_VIEW, "MGG_Texture.depthTexture.target_view (for RT id: %llu)", texture->id);
	}

	device->all_textures.push_back(texture);

	return texture;
}

void MGG_Texture_Destroy(MGG_GraphicsDevice* device, MGG_Texture* texture)
{
	assert(device != nullptr);
	assert(texture != nullptr);

	if (!texture)
		return;

	if (texture->depthTexture)
		MGG_Texture_Destroy(device, texture->depthTexture);

	// If this is an externally owned texture (like an external swapchain or image wrapped in a RenderTarget2D).
	if (texture->isExternal && texture->allocation == VK_NULL_HANDLE)
	{
		// Wait for the device to be idle to safely destroy views before the external caller destroys the underlying VkImage.
		vkDeviceWaitIdle(device->device);

		// Unbind it from any texture slots so they don't keep a dangling pointer to it.
		for (int stage = 0; stage < static_cast<mgint>(MGShaderStage::Count); stage++)
		{
			for (int slot = 0; slot < MAX_TEXTURE_SLOTS; slot++)
			{
				if (device->textures[stage][slot] == texture)
				{
					MGG_GraphicsDevice_SetTexture(device, static_cast<MGShaderStage>(stage), slot, nullptr);
				}
			}
		}

		if (texture->isTarget)
		{
			// If the texture is still bound to a render target,
			// prevent it from keeping a dangling pointer to it.
			bool is_bound = false;
			for (auto& target : device->targets.targets)
			{
				if (target == texture)
				{
					is_bound = true;
					target = nullptr;
				}
			}

			if (is_bound)
			{
				// End the pass that renders to it, and rebind the backbuffer.
				MGVK_EndRenderPass(device, device->frames[device->frameIndex].commandBuffer);
				MGG_GraphicsDevice_SetRenderTargets(device, nullptr, nullptr, 0);
			}

			MGVK_DestroyPipelines(device, [texture](const MGVK_PipelineState& s)
				{
					for (int i = 0; i < s.targets->set.numTargets; i++)
					{
						if (s.targets->set.targets[i] == texture)
						{
							return true;
						}
					}
					return false;
				});

			MGVK_DestroyTargetSets(device, [texture](const MGVK_TargetSetCache* s)
				{
					for (int i = 0; i < s->set.numTargets; i++)
					{
						if (s->set.targets[i] == texture)
						{
							return true;
						}
					}
					return false;
				});
		}

		if (texture->target_view != VK_NULL_HANDLE)
		{
			vkDestroyImageView(device->device, texture->target_view, nullptr);
		}
		if (texture->view != VK_NULL_HANDLE)
		{
			vkDestroyImageView(device->device, texture->view, nullptr);
		}

		delete texture;
		return;
	}

	// Queue the texture for later destruction.
	device->destroyTextures.push(texture);
}

static void MGVK_ClampAndValidateTextureRegion(
	MGG_Texture* texture,
	mgint level,
	mgint slice,
	mgint& x, mgint& y, mgint& z,
	mgint& width, mgint& height, mgint& depth)
{
	assert(texture != nullptr);

	// Calculate the dimensions of the specified mipmap level.
	// Dimensions are halved at each level, with a minimum of 1.
	mgint mipWidth = getMipScalar(level, texture->info.extent.width);
	mgint mipHeight = getMipScalar(level, texture->info.extent.height);
	mgint mipDepth = getMipScalar(level, texture->info.extent.depth);

	// If width and height are 0, assume the user wants to operate on the whole mip level.
	if (width == 0 && height == 0)
	{
		width = mipWidth;
		height = mipHeight;
	}

	if (texture->info.imageType == VK_IMAGE_TYPE_2D)
	{
		depth = 1;
		z = 0;
		mipDepth = 1; // Correct mipDepth for assertions on 2D textures.
	}
	else
	{
		// If depth is 0 for a 3D texture, assume the whole mip depth.
		if (depth == 0)
		{
			depth = mipDepth;
		}
	}

	assert(level >= 0 && level < texture->info.mipLevels);
	assert(slice >= 0 && slice < texture->info.arrayLayers);
}

void MGG_Texture_SetData(MGG_GraphicsDevice* device, MGG_Texture* texture, mgint level, mgint slice, mgint x, mgint y, mgint z, mgint width, mgint height, mgint depth, mgbyte* data, mgint dataBytes)
{
	assert(device != nullptr);
	assert(texture != nullptr);

	MGVK_ClampAndValidateTextureRegion(texture, level, slice, x, y, z, width, height, depth);

	assert(data != nullptr);
	assert(dataBytes > 0);

	// TODO: Pool staging buffers or used discarded ones?

	MGG_Buffer buffer;
	MGVK_BufferCreate(device, dataBytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, VMA_MEMORY_USAGE_CPU_ONLY, &buffer);
	VK_SET_OBJECT_NAME(device->device, buffer.buffer, VK_OBJECT_TYPE_BUFFER, "MGG_Texture_SetData::stagingBuffer");

	void* dest;
	vmaMapMemory(device->allocator, buffer.allocation, &dest);
	memcpy(dest, data, dataBytes);
	vmaUnmapMemory(device->allocator, buffer.allocation);

	// Get a command buffer and fill it... only one thread at a time
	// can do this.  Eventually we could have multiple transfer pools.
	MGVK_Transfer transfer;
	VkCommandBuffer cmd;
	{
		std::lock_guard lock(device->transferMutex);
		cmd = MGVK_BeginNewCommandBuffer(device, device->transferPool);

		MGVK_CmdTransitionImageLayout(cmd, texture->image, texture->layouts[level], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT, level, 1, slice, 1);
		texture->layouts[level] = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
		MGVK_CmdCopyBufferToImage(cmd, buffer.buffer, texture->image, x, y, z, level, slice, width, height, depth);
		MGVK_CmdTransitionImageLayout(cmd, texture->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, texture->optimal_layout, VK_IMAGE_ASPECT_COLOR_BIT, level, 1, slice, 1);
		texture->layouts[level] = texture->optimal_layout;

		transfer.owner = texture;
		transfer.cmd = cmd;
		transfer.staging = buffer;

		VkFenceCreateInfo fenceCreateInfo = {};
		fenceCreateInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
		fenceCreateInfo.flags = 0;
		vkCreateFence(device->device, &fenceCreateInfo, nullptr, &transfer.done);
		VK_SET_OBJECT_NAME(device->device, transfer.done, VK_OBJECT_TYPE_FENCE, "MGVK_Transfer.done");

		vkEndCommandBuffer(cmd);

		std::lock_guard lock2(device->queueMutex);
		VkSubmitInfo submit = {};
		submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
		submit.pNext = nullptr;
		submit.commandBufferCount = 1;
		submit.pCommandBuffers = &cmd;
		submit.signalSemaphoreCount = 0;
		vkQueueSubmit(device->queue, 1, &submit, transfer.done);

		device->pendingTransfers.push_back(transfer);
	}
}

void MGG_Texture_GetData(MGG_GraphicsDevice* device, MGG_Texture* texture, mgint level, mgint slice, mgint x, mgint y, mgint z, mgint width, mgint height, mgint depth, mgbyte* data, mgint dataBytes)
{
	assert(device != nullptr);
	assert(texture != nullptr);

	MGVK_ClampAndValidateTextureRegion(texture, level, slice, x, y, z, width, height, depth);

	assert(data != nullptr);
	assert(dataBytes > 0);

	bool restart_frame = false;

	std::lock_guard lock(device->transferMutex);
	MGVK_WaitPendingTransfers(device, texture);

	std::lock_guard lock2(device->queueMutex);

	auto& frame = device->frames[device->frameIndex];

	if (texture->isTarget)
	{
		if (frame.is_recording && texture->frame == device->frame)
		{
			MGVK_FlushCommands(device, frame);
			restart_frame = true;
		}
	}

	MGG_Buffer buffer;
	MGVK_BufferCreate(device, dataBytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, VMA_MEMORY_USAGE_CPU_ONLY, &buffer);
	VK_SET_OBJECT_NAME(device->device, buffer.buffer, VK_OBJECT_TYPE_BUFFER, "MGG_Texture_GetData::stagingBuffer");

	VkImageLayout originalLayout = texture->layouts[level];
	VkImageAspectFlags aspectMask = DetermineAspectMask(texture->info.format);

	VkCommandBuffer copyCmd = MGVK_BeginNewCommandBuffer(device, device->transferPool);
	MGVK_CmdTransitionImageLayout(copyCmd, texture->image, originalLayout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, aspectMask, level, 1, slice, 1);
	MGVK_CmdCopyImageToBuffer(copyCmd, texture->image, buffer.buffer, x, y, z, level, slice, width, height, depth, aspectMask);
	MGVK_CmdTransitionImageLayout(copyCmd, texture->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, originalLayout, aspectMask, level, 1, slice, 1);
	MGVK_ExecuteAndFreeCommandBuffer(device, copyCmd, device->transferPool);

	void* src;
	vmaMapMemory(device->allocator, buffer.allocation, &src);
	memcpy(data, src, dataBytes);
	vmaUnmapMemory(device->allocator, buffer.allocation);

	vmaDestroyBuffer(device->allocator, buffer.buffer, buffer.allocation);

	if (restart_frame)
		MGVK_BeginCommandBuffer(frame.commandBuffer);
}

MGG_InputLayout* MGG_InputLayout_Create(
	MGG_GraphicsDevice* device,
	MGG_Shader* vertexShader,
	mgint* strides,
	mgint streamCount,
	MGG_InputElement* elements,
	mgint elementCount
	)
{
	assert(device != nullptr);
	assert(streamCount >= 0);
	assert(strides != nullptr);
	assert(elements != nullptr);
	assert(elementCount >= 0);

	auto layout = new MGG_InputLayout();

	layout->bindings.resize(streamCount);
	for (int i = 0; i < streamCount; i++)
	{
		auto& binding = layout->bindings[i];
		binding.binding = i;
		binding.stride = strides[i];
		binding.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
	}

	layout->attributes.resize(elementCount);
	for (int i = 0; i < elementCount; i++)
	{
		const auto element = elements[i];
		auto& attrib = layout->attributes[i];

		attrib.location = i;
		attrib.binding = element.VertexBufferSlot;
		attrib.format = ToVkFormat(element.Format);
		attrib.offset = element.AlignedByteOffset;

		if (element.InstanceDataStepRate > 0)
		{
			// Override input rate for instanced elements.
			layout->bindings[element.VertexBufferSlot].inputRate = VK_VERTEX_INPUT_RATE_INSTANCE;
		}
	}

	return layout;
}

void MGG_InputLayout_Destroy(MGG_GraphicsDevice* device, MGG_InputLayout* layout)
{
	assert(device != nullptr);
	assert(layout != nullptr);

	if (layout == nullptr)
		return;

	delete layout;
}

MGG_Shader* MGG_Shader_Create(MGG_GraphicsDevice* device, MGShaderStage stage, mgbyte* bytecode, mgint sizeInBytes)
{
	assert(device != nullptr);
	assert(bytecode != nullptr);
	assert(sizeInBytes > 0);

	auto shader = new MGG_Shader();
	shader->stage = stage;

	// We store the pre-generated bindings info at the top of the shader bytecode data.
	int uniformCount = 0;
	auto& layoutBindings = shader->bindings;
	{
		uniformCount = *(mgint*)bytecode; bytecode += sizeof(mgint); sizeInBytes -= sizeof(mgint);
		shader->uniformSlots = *(mguint*)bytecode; bytecode += sizeof(mguint); sizeInBytes -= sizeof(mguint);
		shader->textureSlots = *(mguint*)bytecode; bytecode += sizeof(mguint); sizeInBytes -= sizeof(mguint);
		shader->samplerSlots = *(mguint*)bytecode; bytecode += sizeof(mguint); sizeInBytes -= sizeof(mguint);

		memcpy(shader->textureTypes, bytecode, sizeof(MGTextureType) * MAX_TEXTURE_SLOTS);
		bytecode += sizeof(MGTextureType) * MAX_TEXTURE_SLOTS;
		sizeInBytes -= sizeof(MGTextureType) * MAX_TEXTURE_SLOTS;

		int count = *(mgint*)bytecode; bytecode += sizeof(mgint); sizeInBytes -= sizeof(mgint);
		layoutBindings.resize(count);
		memcpy(layoutBindings.data(), bytecode, sizeof(VkDescriptorSetLayoutBinding) * count);

		// The shader bytecode follows.
		bytecode += sizeof(VkDescriptorSetLayoutBinding) * count;
		sizeInBytes -= sizeof(VkDescriptorSetLayoutBinding) * count;
	}

	VkShaderModuleCreateInfo create_info = { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
	create_info.codeSize = sizeInBytes;
	create_info.pCode = (uint32_t*)bytecode;
	VkResult res = vkCreateShaderModule(device->device, &create_info, NULL, &shader->module);
	VK_CHECK_RESULT(res);

	shader->id = ++device->currentShaderId;
	VK_SET_OBJECT_NAME(device->device, shader->module, VK_OBJECT_TYPE_SHADER_MODULE, "MGG_Shader.module (id: %u)", shader->id);

	device->all_shaders.push_back(shader);

	// If the shader has no bindings we still need an empty layout
	// to ensure that the descriptor sets are in the right slots.
	if (layoutBindings.empty())
	{
		VkDescriptorSetLayoutCreateInfo layoutInfo;
		memset(&layoutInfo, 0, sizeof(layoutInfo));
		layoutInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
		layoutInfo.bindingCount = 0;
		layoutInfo.pBindings = nullptr;
		layoutInfo.flags = 0;
		res = vkCreateDescriptorSetLayout(device->device, &layoutInfo, nullptr, &shader->setLayout);
		VK_CHECK_RESULT(res);

		shader->poolInfo = nullptr;
		shader->pool = nullptr;
		shader->writes = nullptr;
		return shader;
	}

	VkDescriptorSetLayoutCreateInfo layoutInfo;
	memset(&layoutInfo, 0, sizeof(layoutInfo));
	layoutInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
	layoutInfo.bindingCount = layoutBindings.size();
	layoutInfo.pBindings = layoutBindings.data();
	layoutInfo.flags = 0;

	res = vkCreateDescriptorSetLayout(device->device, &layoutInfo, nullptr, &shader->setLayout);
	VK_CHECK_RESULT(res);
	VK_SET_OBJECT_NAME(device->device, shader->setLayout, VK_OBJECT_TYPE_DESCRIPTOR_SET_LAYOUT, "MGG_Shader.setLayout (id: %u)", shader->id);

	// Prepare the initial descriptor pool.
	{
		VkDescriptorPoolSize* pool_sizes = new VkDescriptorPoolSize[layoutBindings.size()];

		for (int i = 0; i < layoutBindings.size(); i++)
		{
			auto& b = layoutBindings[i];
			pool_sizes[i].type = b.descriptorType;
			pool_sizes[i].descriptorCount = GetDescriptorPoolSize();
		}

		shader->poolInfo = new VkDescriptorPoolCreateInfo();
		shader->poolInfo->sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
		shader->poolInfo->flags = 0;
		shader->poolInfo->maxSets = GetDescriptorPoolSize();
		shader->poolInfo->poolSizeCount = layoutBindings.size();
		shader->poolInfo->pPoolSizes = pool_sizes;

		res = vkCreateDescriptorPool(device->device, shader->poolInfo, nullptr, &shader->pool);
		VK_CHECK_RESULT(res);
		VK_SET_OBJECT_NAME(device->device, shader->pool, VK_OBJECT_TYPE_DESCRIPTOR_POOL, "MGG_Shader.pool (id: %u)", shader->id);
	}

	// Pre-fill the free descriptor sets now.
	MGVK_FillDescriptorSetCache(device, shader);

	// Prepare the write descriptor set for updates at runtime.
	VkWriteDescriptorSet* write = shader->writes = new VkWriteDescriptorSet[layoutBindings.size()];
	VkDescriptorBufferInfo* bufferInfo = shader->bufferInfo = new VkDescriptorBufferInfo[uniformCount];
	VkDescriptorImageInfo* imageInfo = shader->imageInfo =  new VkDescriptorImageInfo[layoutBindings.size() - uniformCount];
	for (int i = 0; i < layoutBindings.size(); i++)
	{
		auto& b = layoutBindings[i];

		if (b.descriptorType == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC)
		{
			bufferInfo->buffer = NULL;
			bufferInfo->offset = 0;
			bufferInfo->range = VK_WHOLE_SIZE;

			write->sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
			write->pNext = nullptr;
			write->dstSet = nullptr;
			write->dstBinding = b.binding;
			write->dstArrayElement = 0;
			write->descriptorType = b.descriptorType;
			write->descriptorCount = 1;
			write->pImageInfo = nullptr;
			write->pBufferInfo = bufferInfo++;
			write->pTexelBufferView = nullptr;

			write++;
		}
		else if (b.descriptorType == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER)
		{
			imageInfo->imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
			imageInfo->imageView = nullptr;
			imageInfo->sampler = nullptr;

			write->sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
			write->pNext = nullptr;
			write->dstSet = nullptr;
			write->dstBinding = b.binding;
			write->dstArrayElement = 0;
			write->descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
			write->descriptorCount = 1;
			write->pImageInfo = imageInfo++;
			write->pBufferInfo = nullptr;
			write->pTexelBufferView = nullptr;

			write++;
		}
		else if (b.descriptorType == VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE)
		{
			imageInfo->imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
			imageInfo->imageView = nullptr;
			imageInfo->sampler = nullptr;

			write->sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
			write->pNext = nullptr;
			write->dstSet = nullptr;
			write->dstBinding = b.binding;
			write->dstArrayElement = 0;
			write->descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
			write->descriptorCount = 1;
			write->pImageInfo = imageInfo++;
			write->pBufferInfo = nullptr;
			write->pTexelBufferView = nullptr;

			write++;
		}
		else
		{
			assert(0);
		}
	}

	return shader;
}

void MGG_Shader_Destroy(MGG_GraphicsDevice* device, MGG_Shader* shader)
{
	assert(device != nullptr);
	assert(shader != nullptr);

	if (!shader)
		return;

	delete [] shader->bufferInfo;
	delete [] shader->imageInfo;
	delete [] shader->writes;

	for (auto pair : shader->usedSets)
	{
		//vkFreeDescriptorSets(device->device, shader->pool, 1, &pair.second->set);
		delete pair.second;
	}

	while (shader->freeSets.size() > 0)
	{
		auto free = shader->freeSets.front();
		shader->freeSets.pop();

		//vkFreeDescriptorSets(device->device, shader->pool, 1, &free->set);
		delete free;
	}

	vkDestroyDescriptorSetLayout(device->device, shader->setLayout, nullptr);

	vkDestroyDescriptorPool(device->device, shader->pool, nullptr);
	if (shader->poolInfo)
	{
		delete [] shader->poolInfo->pPoolSizes;
		delete shader->poolInfo;
	}

	vkDestroyShaderModule(device->device, shader->module, nullptr);

	mg_remove(device->all_shaders, shader);
	delete shader;
}

MGG_OcclusionQuery* MGG_OcclusionQuery_Create(MGG_GraphicsDevice* device)
{
	assert(device != nullptr);

	auto query = new MGG_OcclusionQuery();

	VkQueryPoolCreateInfo createInfo = { VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO };
	createInfo.queryType = VK_QUERY_TYPE_OCCLUSION;
	createInfo.queryCount = 1;
	query->gpuHasBegun = false;

	VkResult res = vkCreateQueryPool(device->device, &createInfo, nullptr, &query->queryPool);
	VK_CHECK_RESULT(res);
	VK_SET_OBJECT_NAME(device->device, query->queryPool, VK_OBJECT_TYPE_QUERY_POOL, "MGG_OcclusionQuery.queryPool");

	return query;
}

void MGG_OcclusionQuery_Destroy(MGG_GraphicsDevice* device, MGG_OcclusionQuery* query)
{
	assert(device != nullptr);
	assert(query != nullptr);

	if (!query)
		return;

	if (query->queryPool != VK_NULL_HANDLE)
	{
		vkDeviceWaitIdle(device->device);
		vkDestroyQueryPool(device->device, query->queryPool, nullptr);
	}

	delete query;
}

void MGG_OcclusionQuery_Begin(MGG_GraphicsDevice* device, MGG_OcclusionQuery* query)
{
	assert(device != nullptr);
	assert(query != nullptr);
	assert(!query->inBeginEndBlock);

	device->deferredOcclusionQueries.push_back(query);

	query->inBeginEndBlock = true;
	query->isComplete = false;
	query->pixelCount = 0;

	device->renderTargetDirty = true;
}

void MGG_OcclusionQuery_End(MGG_GraphicsDevice* device, MGG_OcclusionQuery* query)
{
	assert(device != nullptr);
	assert(query != nullptr);
	assert(query->inBeginEndBlock);

	auto& frame = device->frames[device->frameIndex];
	assert(frame.is_recording);

    if (query->gpuHasBegun)
    {
        vkCmdEndQuery(frame.commandBuffer, query->queryPool, 0);
		query->gpuHasBegun = false;
    }
    query->inBeginEndBlock = false;

    MGVK_EndRenderPass(device, frame.commandBuffer);
    VK_CHECK_RESULT(vkEndCommandBuffer(frame.commandBuffer));

    VkFence fence;
    VkFenceCreateInfo fenceInfo = { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
    VK_CHECK_RESULT(vkCreateFence(device->device, &fenceInfo, nullptr, &fence));

    VkSubmitInfo submitInfo = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
    submitInfo.commandBufferCount = 1;
    submitInfo.pCommandBuffers = &frame.commandBuffer;
	{
		std::lock_guard lock(device->queueMutex);
		VK_CHECK_RESULT(vkQueueSubmit(device->queue, 1, &submitInfo, fence));
	}

    VK_CHECK_RESULT(vkWaitForFences(device->device, 1, &fence, VK_TRUE, UINT64_MAX));
    vkDestroyFence(device->device, fence, nullptr);

	MGVK_BeginCommandBuffer(frame.commandBuffer);
    device->renderTargetDirty = true;
}

mgbyte MGG_OcclusionQuery_GetResult(MGG_GraphicsDevice* device, MGG_OcclusionQuery* query, mgint& pixelCount)
{
	assert(device != nullptr);
	assert(query != nullptr);
	assert(!query->inBeginEndBlock);

	// If the result is already available from a previous check, return it immediately.
	if (query->isComplete)
	{
		pixelCount = query->pixelCount;
		return true;
	}

	uint64_t result = 0;

	// Poll for the result without waiting. This prevents stalling the CPU.
	// VK_QUERY_RESULT_64_BIT requests a 64-bit integer result.
	VkResult res = vkGetQueryPoolResults(
		device->device,
		query->queryPool,
		0, // firstQuery
		1, // queryCount
		sizeof(uint64_t), // dataSize
		&result,          // pData
		sizeof(uint64_t), // stride
		VK_QUERY_RESULT_64_BIT
	);

	if (res == VK_SUCCESS)
	{
		query->pixelCount = (mgint)result;
		pixelCount = query->pixelCount;
		query->isComplete = true;
		return true;
	}
	else if (res == VK_NOT_READY)
	{
		// The GPU has not finished processing the query yet.
		pixelCount = 0;
		return false;
	}
	else
	{
		// An error occurred.
		VK_CHECK_RESULT(res);
		pixelCount = 0;
		return false; // Return false indicating the result is not available.
	}
}

MGG_Texture* MGG_RenderTarget_WrapNativeHandle(
	MGG_GraphicsDevice* device,
	void* nativeHandle,
	MGSurfaceFormat format,
	mgint width,
	mgint height,
	MGDepthFormat depthFormat,
	mgint multiSampleCount,
	mgbyte externalPresentation)
{
	assert(device != nullptr);
	assert(nativeHandle != nullptr);
	assert(width > 0);
	assert(height > 0);

	auto texture = new MGG_Texture();
	texture->isTarget = true;
	texture->isExternal = true; // Marks as externally owned. Prevents image/memory destruction.
	texture->type = MGTextureType::_2D;
	texture->format = format;
	texture->id = ++device->currentTextureId;
	texture->multiSampleCount = multiSampleCount;
	texture->usage = MGRenderTargetUsage::DiscardContents;

	// Set the externally-owned VkImage. We don't allocate memory.
	texture->image = static_cast<VkImage>(nativeHandle);
	texture->allocation = VK_NULL_HANDLE; // We don't own the image. Prevents us from trying to free image memory.

	// Populate VkImageCreateInfo for view creation.
	VkImageCreateInfo& create_info = texture->info;
	create_info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
	create_info.imageType = ToVkImageType(texture->type);
	create_info.flags = ToVkImageCreateFlags(texture->type);
	create_info.format = ToVkFormat(format);
	create_info.extent.width = width;
	create_info.extent.height = height;
	create_info.extent.depth = 1;
	create_info.mipLevels = 1;
	create_info.arrayLayers = 1;
	create_info.samples = ToVkSampleCount(multiSampleCount);
	create_info.tiling = VK_IMAGE_TILING_OPTIMAL;
	create_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
	create_info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

	// External presentation surfaces (OpenXR swapchains, etc.) should have COLOR_ATTACHMENT_OPTIMAL.
	// Otherwise, set layout for normal shader sampling, as in standard RenderTarget2D.
	VkImageLayout layout = externalPresentation
		? VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL
		: VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

	texture->layouts[0] = layout;
	texture->optimal_layout = layout;

	// Create image view for shader sampling.
	texture->view = CreateImageView(device, texture, 1);
	VK_SET_OBJECT_NAME(device->device,
		texture->view,
		VK_OBJECT_TYPE_IMAGE_VIEW,
		"MGG_Texture.view (External RenderTarget id: %llu)",
		texture->id);

	// Create image view for render target.
	texture->target_view = CreateImageView(device, texture, 1);
	VK_SET_OBJECT_NAME(device->device,
		texture->target_view,
		VK_OBJECT_TYPE_IMAGE_VIEW,
		"MGG_Texture.target_view (External RenderTarget id: %llu)",
		texture->id);

	// Create depth buffer if requested (owned by this texture wrapper).
	if (depthFormat != MGDepthFormat::None)
	{
		texture->depthFormat = depthFormat;
		texture->depthTexture = CreateDepthTexture(device, ToVkFormat(depthFormat), width, height, multiSampleCount);

		VK_SET_OBJECT_NAME(device->device,
			texture->depthTexture->image,
			VK_OBJECT_TYPE_IMAGE,
			"MGG_Texture.depthTexture (External RenderTarget id: %llu)",
			texture->id);

		texture->depthTexture->target_view = CreateImageView(device,
			texture->depthTexture,
			1);

		VK_SET_OBJECT_NAME(device->device,
			texture->depthTexture->target_view,
			VK_OBJECT_TYPE_IMAGE_VIEW,
			"MGG_Texture.depthTexture.target_view (External RenderTarget id: %llu)",
			texture->id);
	}

	return texture;
}

MG_EXPORT void MGG_GraphicsDevice_GetNativeHandles(const MGG_GraphicsDevice* device, MGP_NativeGraphicsHandles* handles)
{
	if (!device || !handles)
	{
		return;
	}

	handles->Backend          = MGGraphicsBackend::Vulkan;
	handles->Instance         = device->instance;
	handles->PhysicalDevice   = device->physicalDevice;
	handles->LogicalDevice    = device->device;
	handles->Queue            = static_cast<void*>(device->queue);
	handles->QueueFamilyIndex = static_cast<mgint>(device->graphicsQueueFamily);
	handles->QueueIndex       = 0;
}
