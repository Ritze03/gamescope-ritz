#include "PaneFx.h"

#include "main.hpp"
#include "rendervulkan.hpp"
#include "steamcompmgr.hpp"
#include "log.hpp"

#include "backends/imgui_impl_vulkan.h"

#include "pane_fx_frag.h"
#include "pane_fx_vert.h"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <thread>

namespace gamescope::panefx
{
	namespace
	{
		LogScope s_Log( "pane_fx" );
		VkPipeline s_Pipelines[ (int)Fx::Count ] = {};
		std::atomic<int> s_nState = 0;      // 0 nothing yet, 1 being made, 2 ready, 3 not possible here

		VkShaderModule Module( const uint32_t *pCode, size_t cb )
		{
			const VkShaderModuleCreateInfo info = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = cb, .pCode = pCode };
			VkShaderModule m = VK_NULL_HANDLE;
			g_device.vk.CreateShaderModule( g_device.device(), &info, nullptr, &m );
			return m;
		}

		// The ImGui backend's own pipeline (imgui_impl_vulkan.cpp) with another fragment shader.
		void Make( VkPipelineLayout layout )
		{
			const VkShaderModule vert = Module( pane_fx_vert, sizeof( pane_fx_vert ) ), frag = Module( pane_fx_frag, sizeof( pane_fx_frag ) );
			bool bOk = vert && frag;
			for ( int i = 0; bOk && i < (int)Fx::Count; i++ )
			{
				const VkSpecializationMapEntry entry = { .constantID = 0, .offset = 0, .size = sizeof( int ) };
				const VkSpecializationInfo mode = { .mapEntryCount = 1, .pMapEntries = &entry, .dataSize = sizeof( int ), .pData = &i };
				const VkPipelineShaderStageCreateInfo stages[] = {
					{ .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vert, .pName = "main" },
					{ .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = frag, .pName = "main", .pSpecializationInfo = &mode },
				};
				const VkVertexInputBindingDescription binding = { .stride = sizeof( ImDrawVert ), .inputRate = VK_VERTEX_INPUT_RATE_VERTEX };
				const VkVertexInputAttributeDescription attributes[] = {
					{ .location = 0, .format = VK_FORMAT_R32G32_SFLOAT, .offset = offsetof( ImDrawVert, pos ) },
					{ .location = 1, .format = VK_FORMAT_R32G32_SFLOAT, .offset = offsetof( ImDrawVert, uv ) },
					{ .location = 2, .format = VK_FORMAT_R8G8B8A8_UNORM, .offset = offsetof( ImDrawVert, col ) },
				};
				const VkPipelineVertexInputStateCreateInfo vertex = { .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
					.vertexBindingDescriptionCount = 1, .pVertexBindingDescriptions = &binding, .vertexAttributeDescriptionCount = 3, .pVertexAttributeDescriptions = attributes };
				const VkPipelineInputAssemblyStateCreateInfo assembly = { .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST };
				const VkPipelineViewportStateCreateInfo viewport = { .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, .viewportCount = 1, .scissorCount = 1 };
				const VkPipelineRasterizationStateCreateInfo raster = { .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
					.polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE, .frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE, .lineWidth = 1.0f };
				const VkPipelineMultisampleStateCreateInfo samples = { .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT };
				const VkPipelineDepthStencilStateCreateInfo depth = { .sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO };
				const bool bInvert = i == (int)Fx::Invert;     // c * ( 1 - there ) + there * ( 1 - c )
				const VkPipelineColorBlendAttachmentState attachment = {
					.blendEnable = VK_TRUE,
					.srcColorBlendFactor = bInvert ? VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR : VK_BLEND_FACTOR_SRC_ALPHA,
					.dstColorBlendFactor = bInvert ? VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR : VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
					.colorBlendOp = VK_BLEND_OP_ADD,
					.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE,
					.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
					.alphaBlendOp = VK_BLEND_OP_ADD,
					.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT,
				};
				const VkPipelineColorBlendStateCreateInfo blend = { .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, .attachmentCount = 1, .pAttachments = &attachment };
				const VkDynamicState states[] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
				const VkPipelineDynamicStateCreateInfo dynamic = { .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, .dynamicStateCount = 2, .pDynamicStates = states };
				const VkFormat eFormat = VK_FORMAT_B8G8R8A8_UNORM;     // the overlay's texture, SettingsOverlay.cpp
				const VkPipelineRenderingCreateInfo rendering = { .sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO, .colorAttachmentCount = 1, .pColorAttachmentFormats = &eFormat };
				const VkGraphicsPipelineCreateInfo info = { .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .pNext = &rendering, .stageCount = 2, .pStages = stages,
					.pVertexInputState = &vertex, .pInputAssemblyState = &assembly, .pViewportState = &viewport, .pRasterizationState = &raster, .pMultisampleState = &samples,
					.pDepthStencilState = &depth, .pColorBlendState = &blend, .pDynamicState = &dynamic, .layout = layout };
				bOk = g_device.vk.CreateGraphicsPipelines( g_device.device(), VK_NULL_HANDLE, 1, &info, nullptr, &s_Pipelines[ i ] ) == VK_SUCCESS;
			}
			if ( vert ) g_device.vk.DestroyShaderModule( g_device.device(), vert, nullptr );
			if ( frag ) g_device.vk.DestroyShaderModule( g_device.device(), frag, nullptr );
			if ( !bOk )
				s_Log.errorf( "no pipelines for the menu's pictures, they are drawn without" );
			s_nState.store( bOk ? 2 : 3, std::memory_order_release );
			vulkan_free_compiler_memory();
		}

		ImGui_ImplVulkan_RenderState *State() { return (ImGui_ImplVulkan_RenderState *)ImGui::GetPlatformIO().Renderer_RenderState; }

		void OnFirst( const ImDrawList *, const ImDrawCmd * )
		{
			int nNone = 0;
			if ( State() && s_nState.compare_exchange_strong( nNone, 1 ) )
				std::thread( Make, State()->PipelineLayout ).detach();
		}
		void OnBind( const ImDrawList *, const ImDrawCmd *pCmd )
		{
			if ( ImGui_ImplVulkan_RenderState *pState = State() )
				g_device.vk.CmdBindPipeline( pState->CommandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, s_Pipelines[ (int)(intptr_t)pCmd->UserCallbackData ] );
		}
	}

	bool Begin( ImDrawList *pDl, Fx eFx )
	{
		const int nState = s_nState.load( std::memory_order_acquire );
		if ( nState == 0 )
			pDl->AddCallback( OnFirst, nullptr );
		if ( nState != 2 )
		{
			if ( nState != 3 )
				force_repaint();
			return false;
		}
		pDl->AddCallback( OnBind, (void *)(intptr_t)eFx );
		return true;
	}
	void End( ImDrawList *pDl ) { pDl->AddCallback( ImGui::GetPlatformIO().DrawCallback_ResetRenderState, nullptr ); }

	ImU32 FilterParams( float flRawSharpness, bool bHalve, float flTimes )
	{
		return ImGui::ColorConvertFloat4ToU32( ImVec4( std::clamp( flRawSharpness, 0.0f, 1.0f ), bHalve ? 1.0f : 0.0f, std::clamp( ( flTimes - 1.0f ) / 7.0f, 0.0f, 1.0f ), 1.0f ) );
	}
}
