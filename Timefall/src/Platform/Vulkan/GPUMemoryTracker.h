#pragma once

#include "Timefall/Core/Core.h"

#include <cstdint>

namespace Timefall
{
	enum class GPUMemCategory : uint8_t { Textures = 0, Buffers, Framebuffers, Count };

	// Byte ledger of VMA allocations keyed by (category, tracker id). Re-Track with the same id
	// replaces the old size (resize). Counts bytes wherever they landed, VRAM or system RAM
	class TF_API GPUMemoryTracker
	{
	public:
		// spilled: meant for VRAM, landed in system RAM
		static void Track(GPUMemCategory category, uint32_t id, uint64_t bytes, bool spilled = false);
		static void Untrack(GPUMemCategory category, uint32_t id);

		// Once per frame, after vmaSetCurrentFrameIndex refreshed the budget: plots it, logs budget crossings
		static void OnFrame();

		static void GetVramBudget(uint64_t& usedBytes, uint64_t& budgetBytes); // device-local heaps only
		static uint64_t GetBytes(GPUMemCategory category);
		static uint64_t GetTotalBytes();
		static uint64_t GetSpilledBytes();
		static uint32_t GetSpilledCount();
	};
}
