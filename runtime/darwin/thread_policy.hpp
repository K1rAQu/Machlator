#pragma once

// Thread placement and CPU use of the Darwin layer (runtime audit D4 and D2, docs/runtime-audit.md, phase 2 steps 6
// and 7). The game is GPU-bound in the open world, so these switches are about wasted CPU time and heat and about
// where the frame's threads run, not about raw throughput; each one is an A/B arm for a phone run.
//
// Every setter is meant to be called once at start, before the game's threads exist (launcher -> JNI, like
// set_legacy_sync). The launcher calls come before the log file is open, so the setters' own lines only reach logcat:
// one "Thread policy" line with every value, and one "CPU layout" line, are written to the log file the first time
// a thread starts or asks for a QoS class after the file is open.
//
// Implementation: darwin_threads.cpp (policy, affinity, CPU count, sched_yield); darwin_sysctl_env.cpp answers the
// CPU-count keys through reported_cpu_count(); darwin_crt.cpp binds the game's _sched_yield to darwin_sched_yield.

#include <cstdint>

namespace machlator::darwin {

// D4a - NEW DEFAULT (true). The runtime's own frame threads (Metal completion, present / frame-generation pacer,
// AudioQueue worker) call apply_runtime_thread_policy() at their start and get the priority of
// the game's QoS USER_INTERACTIVE threads (nice -4; nice 0 when the QoS mapping is off by the marker machlator_no_qos)
// and a 10 us timer slack (Android's default for a foreground app is 50 us, which a deadline sleep of the pacer
// overshoots by up to that much). false = old path: those threads keep the nice value and timer slack they inherited
// from whichever thread created them.
void set_runtime_thread_policy(bool enabled);

// D4b - EXPERIMENT (default false). Threads that ask for QoS USER_INTERACTIVE (0x21) or USER_INITIATED (0x19) - in
// this game GameThread and redDispatcher1-7 - and the runtime threads under D4a are bound to the big cores: every
// core except the slowest class, found at run time from /sys/devices/system/cpu/cpuN/cpufreq/cpuinfo_max_freq (or
// cpu_capacity), intersected with the cores the process may use (its cpuset / the launcher's CPU mask). A thread that
// later asks for a lower class is unbound again. Threads the game creates from a bound thread start unbound.
void set_big_core_affinity(bool enabled);

// D4c - EXPERIMENT (default 0 = the cores the process may use: its cpuset and the launcher's "CPU cores" mask, which
// jni_bridge applies to every thread before the game starts). The number of CPUs the game is told, everywhere it can
// read it here: sysctl hw.ncpu / hw.activecpu / hw.physicalcpu(_max) / hw.logicalcpu(_max), sysctl {CTL_HW, HW_NCPU}
// and {CTL_HW, HW_AVAILCPU}, sysconf _SC_NPROCESSORS_CONF (57) / _SC_NPROCESSORS_ONLN (58), and NSProcessInfo
// processorCount / activeProcessorCount through darwin_reported_cpu_count(). Values above 256 are clamped.
void set_reported_cpu_count(int count);

// D2 - EXPERIMENT (default false). sched_yield is staged per thread: the first calls of a run of consecutive calls
// from one call site pause ~300 ns in user space (no system call), the next ones call sched_yield, and from the 65th
// call on each one sleeps 50 us. false = every call is a plain sched_yield (counted in both modes; the "Darwin yield"
// log line shows the calls of each stage and the call sites of long runs).
void set_staged_yield(bool enabled);

// The runtime's own frame threads call this as their first statement (after naming themselves). `role` is a short
// word for the log, e.g. "completion", "present", "audio-queue". Cheap; never blocks; logs what it did
// (and any refusal by the kernel with its errno).
void apply_runtime_thread_policy(const char* role);

// Threads that run the game's work without asking for a QoS class of their own (the GCD queue workers): under the
// affinity experiment, drops a big-core binding inherited from the thread that created them. No-op otherwise.
void reset_inherited_affinity();

// Pipeline / shader compile threads (the runtime's own background work) call this at their start: they are bound to
// the middle core classes - every class except the slowest and the fastest one (8s Gen 4: cores 2-6, 2.8 and 3.0 GHz;
// not core 7 at 3.2 GHz, not cores 0-1 at 2.0 GHz) - intersected with the cores the process may use, and get `nice`.
// A compile is a fixed amount of work: on a core one class below the top it costs less energy (heat) for a few per
// cent more time, and the fastest core stays free for the game's render thread. With fewer than three classes, or
// when the intersection is empty, the thread stays unbound (logged once). Returns the cores as text ("2-6").
const char* apply_compile_thread_policy(const char* role, int nice);
// Middle-class cores the process may use (0 when there are none): the useful number of compile threads.
int compile_core_count();

// Bulk compiles before the game starts (the PSO warm-up): every core the process may use except a small fastest class
// (8s Gen 4: cores 0-6, not the 3.2 GHz core 7, which heats up the most per unit of work), and `nice`. How many of
// them work at once is decided by gfx::metal::compile_gov (temperature). Returns the cores as text.
const char* apply_bulk_compile_thread_policy(const char* role, int nice);
// The cores apply_bulk_compile_thread_policy binds to (at least 1).
int bulk_compile_core_count();

// The CPU count the game is told (the override, or the cores the process may use: device::usable_cpu_count()).
int reported_cpu_count();
// true while the launcher's experiment override decides that count.
bool reported_cpu_count_is_override();

}  // namespace machlator::darwin

// The same as machlator::darwin::reported_cpu_count(), for C-style callers (frameworks_core.cpp's NSProcessInfo).
extern "C" int darwin_reported_cpu_count();

// The game's _sched_yield import (darwin_crt.cpp binds it here).
extern "C" int darwin_sched_yield();
