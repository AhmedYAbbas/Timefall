#include "tfpch.h"

#include "Platform/Vulkan/GPUMemoryTracker.h"
#include "Platform/Vulkan/VulkanContext.h"

#include <vk_mem_alloc.h>
#include <mutex>

namespace Timefall
{
	namespace
	{
		struct LedgerEntry
		{
			uint64_t Bytes = 0;
			bool Spilled = false;
		};

		struct CategoryLedger
		{
			std::unordered_map<uint32_t, LedgerEntry> Allocations;
			uint64_t TotalBytes = 0;
		};

		std::mutex s_Mutex;
		CategoryLedger s_Ledgers[(size_t)GPUMemCategory::Count];
		uint64_t s_SpilledBytes = 0;
		uint32_t s_SpilledCount = 0;
		bool s_OverBudget = false;

		constexpr const char* s_PlotNames[] = {"GPU Allocations Textures", "GPU Allocations Buffers", "GPU Allocations Framebuffers"};

		double ToMiB(uint64_t bytes)
		{
			return (double)bytes / (1024.0 * 1024.0);
		}

		void EmitPlots()
		{
			uint64_t total = 0;
			for (size_t i = 0; i < (size_t)GPUMemCategory::Count; ++i)
			{
				TF_PROFILE_PLOT(s_PlotNames[i], (int64_t)s_Ledgers[i].TotalBytes);
				total += s_Ledgers[i].TotalBytes;
			}
			TF_PROFILE_PLOT("GPU Allocations Total", (int64_t)total);
		}

		void RemoveSpill(const LedgerEntry& entry)
		{
			if (!entry.Spilled)
				return;

			s_SpilledBytes -= entry.Bytes;
			s_SpilledCount--;
		}
	}

	void GPUMemoryTracker::Track(GPUMemCategory category, uint32_t id, uint64_t bytes, bool spilled)
	{
		std::scoped_lock lock(s_Mutex);
		CategoryLedger& ledger = s_Ledgers[(size_t)category];
		LedgerEntry& entry = ledger.Allocations[id];
		ledger.TotalBytes += bytes - entry.Bytes;
		RemoveSpill(entry);

		entry = {.Bytes = bytes, .Spilled = spilled};
		if (spilled)
		{
			s_SpilledBytes += bytes;
			s_SpilledCount++;
		}

		EmitPlots();
	}

	void GPUMemoryTracker::Untrack(GPUMemCategory category, uint32_t id)
	{
		std::scoped_lock lock(s_Mutex);
		CategoryLedger& ledger = s_Ledgers[(size_t)category];
		if (auto it = ledger.Allocations.find(id); it != ledger.Allocations.end())
		{
			ledger.TotalBytes -= it->second.Bytes;
			RemoveSpill(it->second);
			ledger.Allocations.erase(it);
			EmitPlots();
		}
	}

	void GPUMemoryTracker::OnFrame()
	{
		uint64_t used = 0, budget = 0;
		GetVramBudget(used, budget);

		TF_PROFILE_PLOT("VRAM Usage", (int64_t)used);
		TF_PROFILE_PLOT("VRAM Budget", (int64_t)budget);

		const bool over = used > budget;
		if (over == s_OverBudget)
			return;

		s_OverBudget = over;
		if (over)
			TF_CORE_WARN("VRAM over budget: {0:.1f} / {1:.1f} MiB - new allocations may land in system RAM and resident ones may be "
						 "evicted",
				ToMiB(used), ToMiB(budget));
		else
			TF_CORE_INFO("VRAM back under budget: {0:.1f} / {1:.1f} MiB", ToMiB(used), ToMiB(budget));
	}

	void GPUMemoryTracker::GetVramBudget(uint64_t& usedBytes, uint64_t& budgetBytes)
	{
		usedBytes = budgetBytes = 0;

		const VmaAllocator allocator = VulkanContext::Get().GetAllocator();
		if (!allocator)
			return;

		VmaBudget budgets[VK_MAX_MEMORY_HEAPS]{};
		vmaGetHeapBudgets(allocator, budgets);

		const VkPhysicalDeviceMemoryProperties* props = nullptr;
		vmaGetMemoryProperties(allocator, &props);

		for (uint32_t i = 0; i < props->memoryHeapCount; i++)
		{
			if (!(props->memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT))
				continue;

			usedBytes += budgets[i].usage;
			budgetBytes += budgets[i].budget;
		}
	}

	uint64_t GPUMemoryTracker::GetBytes(GPUMemCategory category)
	{
		std::scoped_lock lock(s_Mutex);
		return s_Ledgers[(size_t)category].TotalBytes;
	}

	uint64_t GPUMemoryTracker::GetTotalBytes()
	{
		std::scoped_lock lock(s_Mutex);
		uint64_t total = 0;
		for (const CategoryLedger& ledger : s_Ledgers)
			total += ledger.TotalBytes;
		return total;
	}

	uint64_t GPUMemoryTracker::GetSpilledBytes()
	{
		std::scoped_lock lock(s_Mutex);
		return s_SpilledBytes;
	}

	uint32_t GPUMemoryTracker::GetSpilledCount()
	{
		std::scoped_lock lock(s_Mutex);
		return s_SpilledCount;
	}
}
