// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

// PCSX2's common/Linux/LnxHostSys.cpp and LnxMisc.cpp for Horizon (Nintendo Switch homebrew, libnx), as far as the
// GS uses them: no memory mapping (only the x86 JIT rasterizer reserved code memory, and it is not built here), no
// shared memory, no screensaver or mouse, the clock from the system tick.

#include "common/Assertions.h"
#include "common/Console.h"
#include "common/HostSys.h"
#include "common/Pcsx2Types.h"
#include "common/Threading.h"
#include "common/WindowInfo.h"

#include <cstdio>
#include <ctime>
#include <string>
#include <unistd.h>

#include "hzn_sys.h"

void HostSys::MemProtect(void* baseaddr, size_t size, const PageProtectionMode& mode)
{
	pxFail("MemProtect() is not supported on Horizon");
}

std::string HostSys::GetFileMappingName(const char* prefix)
{
	return prefix;
}

void* HostSys::CreateSharedMemory(const char* name, size_t size)
{
	return nullptr;
}

void HostSys::DestroySharedMemory(void* ptr)
{
}

size_t HostSys::GetRuntimePageSize()
{
	return 0x1000;
}

size_t HostSys::GetRuntimeCacheLineSize()
{
	return 64; // Cortex-A57
}

SharedMemoryMappingArea::SharedMemoryMappingArea(u8* base_ptr, size_t size, size_t num_pages)
	: m_base_ptr(base_ptr)
	, m_size(size)
	, m_num_pages(num_pages)
{
}

SharedMemoryMappingArea::~SharedMemoryMappingArea() = default;

std::unique_ptr<SharedMemoryMappingArea> SharedMemoryMappingArea::Create(size_t size, bool jit)
{
	return nullptr;
}

u8* SharedMemoryMappingArea::Map(void* file_handle, size_t file_offset, void* map_base, size_t map_size, const PageProtectionMode& mode)
{
	return nullptr;
}

bool SharedMemoryMappingArea::Unmap(void* map_base, size_t map_size, bool is_file)
{
	return false;
}

void HostSys::FlushInstructionCache(void* address, u32 size)
{
	__builtin___clear_cache(reinterpret_cast<char*>(address), reinterpret_cast<char*>(address) + size);
}

u64 GetPhysicalMemory()
{
	return hznMemoryTotal();
}

u64 GetAvailablePhysicalMemory()
{
	const u64 total = hznMemoryTotal(), used = hznMemoryUsed();
	return total > used ? total - used : 0;
}

u64 GetTickFrequency()
{
	return 1000000000;
}

u64 GetCPUTicks()
{
	return hznNowNs();
}

std::string GetOSVersionString()
{
	return "Horizon";
}

bool Common::InhibitScreensaver(bool inhibit)
{
	return false;
}

void Common::SetMousePosition(int x, int y)
{
}

bool Common::AttachMousePositionCb(std::function<void(int, int)> cb)
{
	return false;
}

void Common::DetachMousePositionCb()
{
}

bool Common::PlaySoundAsync(const char* path)
{
	return false;
}

void Threading::Sleep(int ms)
{
	hznSleepNs(static_cast<s64>(ms) * 1000000);
}

void Threading::SleepUntil(u64 ticks)
{
	const u64 now = GetCPUTicks();
	if (ticks > now)
		hznSleepNs(static_cast<s64>(ticks - now));
}
