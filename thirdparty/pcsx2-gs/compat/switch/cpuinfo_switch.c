// cpuinfo (github.com/pytorch/cpuinfo) reads /proc and /sys on ARM Linux, which Horizon does not have. PCSX2's GS
// asks it only for the CPU's name and its cores (common/HostSys.cpp): the Switch's four Cortex-A57 at the clock
// sys-clk sets, of which an application may use three.
#include <cpuinfo.h>
#include <stdbool.h>
#include <stddef.h>

static struct cpuinfo_package s_package = {.name = "NVIDIA Tegra X1 (Cortex-A57)", .processor_count = 3, .core_count = 3,
                                           .cluster_count = 1};
static struct cpuinfo_cluster s_cluster = {.processor_count = 3, .core_count = 3, .frequency = 1785000000};

bool cpuinfo_initialize(void) { return true; }
void cpuinfo_deinitialize(void) {}
const struct cpuinfo_package *cpuinfo_get_package(uint32_t index) { return index == 0 ? &s_package : NULL; }
const struct cpuinfo_package *cpuinfo_get_packages(void) { return &s_package; }
uint32_t cpuinfo_get_packages_count(void) { return 1; }
uint32_t cpuinfo_get_processors_count(void) { return 3; }
uint32_t cpuinfo_get_cores_count(void) { return 3; }
uint32_t cpuinfo_get_clusters_count(void) { return 1; }
const struct cpuinfo_cluster *cpuinfo_get_clusters(void) { return &s_cluster; }
const struct cpuinfo_cluster *cpuinfo_get_cluster(uint32_t index) { return index == 0 ? &s_cluster : NULL; }
