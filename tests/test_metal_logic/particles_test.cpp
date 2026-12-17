// metal_runtime_particles.hpp: telling Unreal Engine's and RE Engine's particle kernels, their group size, the file of built
// pipelines.

#include <cstdio>
#include <string>
#include <thread>
#include <vector>

#include "graphics/metal/metal_runtime_particles.hpp"

using namespace machlator::gfx::metal;

namespace {
int g_failed = 0;
void check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok" : "FAILED", what);
    if (!ok) ++g_failed;
}

KernelKind kind(const std::string& s) { return kernel_kind(reinterpret_cast<const uint8_t*>(s.data()), s.size()); }
bool particle(const std::string& s) { return kind(s) == KernelKind::Particles; }

void test_names() {
    check(particle(std::string(3, '\0') + "BC..RWInstanceCounts" + std::string(2, '\0') + "RWOutputFloat.."), "a kernel with counts and float outputs is one");
    check(particle("RWOutputHalf RWInstanceCounts"), "with half outputs only, too");
    check(!particle("RWInstanceCounts InstanceTransforms"), "instance counts alone are not enough (culling)");
    check(!particle("RWOutputFloat"), "nor are outputs alone");
    check(!particle(""), "nothing is not one");
    // As the names lie in the AIR of Palworld's kernels.
    check(kind("air.arg_nameRadixSortUBair.texture<uint, write>OutKeysOutValuesInKeysInValuesInOffsets") == KernelKind::Sort, "the radix sort");
    check(kind("OutKeysNiagaraOutParticleIndicesSortKeysParams") == KernelKind::SortKeys, "the keys it sorts by");
    check(kind("OutKeysOutValues") == KernelKind::None, "another sort is neither");
    check(kind("GPUScenePrimitiveSceneDataRWGPUSceneInstanceSceneDataRWGPUSceneInstancePayloadDataRW") == KernelKind::IntoScene,
          "mesh particles into the scene");
    check(kind("GPUSceneInstanceSceneDataRWFirstItem_NumItems") == KernelKind::None, "another writer of the scene is small: left out");
    check(kind("InstanceIdsBufferOutInViewsHZBTexture") == KernelKind::None, "so is the culling of instances");
    check(kernel_kind_threads(KernelKind::Sort) == 128 && kernel_kind_threads(KernelKind::SortKeys) == 64 &&
          kernel_kind_threads(KernelKind::IntoScene) == 64 && kernel_kind_threads(KernelKind::Particles) == 0, "their group sizes");
    // RE Engine, as in the AIR of Resident Evil Village.
    const std::string emitter = "air.arg_nametype_EmitterEmitterfloat4x4cbWMatrixcbTransformuint2cbRangeDivideintcbSpawnNumcbFlags";
    check(kind(emitter + "..EmitCS..") == KernelKind::EffectStep && kind("UpdateCS" + emitter) == KernelKind::EffectStep,
          "what emits and what moves an effect's particles");
    check(kind("InitializeParticleItemCS" + emitter) == KernelKind::EffectStart, "what makes them ready");
    check(kind("PostUpdateRibbonLengthCS" + emitter) == KernelKind::None, "another kernel with an emitter's constants is none");
    check(kind("UpdateCS cbuffer PerFrame") == KernelKind::None, "nor another engine's UpdateCS");
    check(effect_kernel_named("EmitCS") == KernelKind::EffectStep && effect_kernel_named("UpdateCS") == KernelKind::EffectStep &&
          effect_kernel_named("InitializeParticleItemCS") == KernelKind::EffectStart &&
          effect_kernel_named("PostUpdateCS") == KernelKind::None && effect_kernel_named("") == KernelKind::None, "by name alone");
    check(kernel_kind_threads(KernelKind::EffectStep) == 32 && kernel_kind_threads(KernelKind::EffectStart) == 32, "32 threads");
    const std::string air = "air.arg_type_nameuintair.arg_nameInKeysair.textureOutKeys" + std::string(1, '\0') + "BC";
    const auto text = [&air](size_t n, size_t most) { return argument_text(reinterpret_cast<const uint8_t*>(air.data()), n, most); };
    check(text(air.size(), 240) == "InKeysair.textureOutKeys", "the arguments for the log end with the text");
    check(text(air.size(), 6) == "InKeys" && text(air.size() - 10, 240) == "InKeysair.texture", "or with the room there is");
    check(text(20, 240).empty() && text(0, 240).empty(), "no mark, no text");
}

// A module of declarations only: group arrays of the given lengths, and a Private array that must not count.
std::vector<uint32_t> module_with(const std::vector<uint32_t>& lengths) {
    std::vector<uint32_t> m{0x07230203, 0x00010600, 0, 1000, 0};
    auto op = [&m](uint32_t code, std::vector<uint32_t> w) {
        m.push_back(static_cast<uint32_t>(w.size() + 1) << 16 | code);
        m.insert(m.end(), w.begin(), w.end());
    };
    op(21, {1, 32, 0});  // %1 = OpTypeInt 32 0
    op(43, {1, 2, 512});
    op(28, {3, 1, 2});
    op(32, {4, 6, 3});   // Private
    op(59, {4, 5, 6});
    op(32, {6, 4, 1});   // a group variable that is no array
    op(59, {6, 7, 4});
    uint32_t id = 10;
    for (const uint32_t n : lengths) {
        op(43, {1, id, n});
        op(28, {id + 1, 1, id});
        op(32, {id + 2, 4, id + 1});
        op(59, {id + 2, id + 3, 4});
        id += 4;
    }
    op(54, {1, 900, 0, 1});  // OpFunction: nothing after it is read
    op(59, {12, 901, 4});
    return m;
}

void test_group_size() {
    check(threadgroup_array_length(module_with({4, 64, 16})) == 64, "the longest group array is the size");
    check(threadgroup_array_length(module_with({128, 32, 8, 2})) == 128, "128 threads");
    check(threadgroup_array_length(module_with({})) == 0, "no group array: not known");
    check(threadgroup_array_length(module_with({16, 4})) == 0, "too short for a group");
    check(threadgroup_array_length(module_with({100})) == 0, "not a power of two");
    auto cut = module_with({64});
    cut.resize(cut.size() - 9);
    threadgroup_array_length(cut);
    check(threadgroup_array_length({}) == 0, "an empty module");
}

std::vector<uint8_t> bytes(size_t n, uint8_t seed) {
    std::vector<uint8_t> v(n);
    for (size_t i = 0; i < n; ++i) v[i] = static_cast<uint8_t>(seed + i * 7);
    return v;
}

void test_pack(const std::string& path) {
    ::unlink(path.c_str());
    const PipelinePack::Size s64{64, 1, 1}, s128{128, 1, 1};
    const auto a = bytes(100'000, 1), b = bytes(333, 9);
    uint64_t whole = 0;
    {
        PipelinePack p;
        check(!p.is_open() && !p.has(1, s64) && p.read(1, s64).empty(), "a pack that is not open has nothing");
        check(p.open(path) && p.pipelines() == 0, "a new file is made");
        p.begin(1);
        check(!p.settled(1) && !p.has(1, s64), "begun is not built");
        check(p.add(1, s64, a) && p.add(2, s128, b), "two are added");
        check(p.has(1, s64) && !p.has(1, s128) && p.has(2, s128), "each under its own size");
        check(p.read(1, s64) == a && p.read(2, s128) == b, "and read back at once");
        p.unusable(3);
        p.file_done(77, 5, 12);
        check(!p.add(4, s64, {}), "nothing to add is refused");
        whole = p.bytes();
    }
    {
        PipelinePack p;
        uint32_t unknown = 0, states = 0;
        check(p.open(path) && p.pipelines() == 2 && p.bytes() == whole, "the next run finds both");
        check(p.read(1, s64) == a && p.read(2, s128) == b, "with their data");
        check(p.settled(1) && p.settled(3) && !p.settled(5), "what cannot be built is settled as well");
        check(p.file_is_done(77, &unknown, &states) && unknown == 5 && states == 12 && !p.file_is_done(78, &unknown, &states),
              "a shader file that needs no more reading");
        p.begin(5);
    }
    {
        PipelinePack p;
        p.open(path);
        check(!p.settled(5), "a process that ended once during a build: tried again");
        p.begin(5);
        check(p.settled(5), "twice: left alone");
        whole = p.bytes();
    }
    // Killed in the middle of a record: the end is dropped, the rest stays and can be added to.
    {
        FILE* f = std::fopen(path.c_str(), "ab");
        const std::string half(30, 'K');
        std::fwrite(half.data(), 1, half.size(), f);
        std::fclose(f);
        PipelinePack p;
        check(p.open(path) && p.bytes() == whole && p.read(1, s64) == a, "a record that was cut off is dropped");
        check(p.add(6, s64, b) && p.read(6, s64) == b, "and the next one takes its place");
    }
    {
        PipelinePack p;
        check(p.open(path) && p.read(6, s64) == b, "and is found by the next run");
    }
    // Data that changed on the disk is not handed to the driver.
    {
        FILE* f = std::fopen(path.c_str(), "r+b");
        std::fseek(f, 8 + 48 + 48 + 500, SEEK_SET);  // the file's mark, "begun", the record, then data of kernel 1
        std::fputc(0xEE, f);
        std::fclose(f);
        PipelinePack p;
        check(p.open(path) && p.has(1, s64) && p.read(1, s64).empty() && p.read(2, s128) == b, "damaged data reads as none");
    }
    {
        FILE* f = std::fopen(path.c_str(), "wb");
        std::fputs("something else entirely", f);
        std::fclose(f);
        PipelinePack p;
        check(p.open(path) && p.pipelines() == 0 && p.add(1, s64, a), "a foreign file is started anew");
    }
    // A driver that keeps its pipelines itself: only that they are there.
    {
        PipelinePack p;
        p.open(path);
        p.begin(50);
        check(p.keep(50, s64) && p.settled(50) && p.kept(50, s64) && !p.kept(50, s128), "one the driver keeps is settled");
        check(!p.has(50, s64) && p.read(50, s64).empty() && !p.kept(1, s64), "but has no data here");
    }
    {
        PipelinePack p;
        p.open(path);
        check(p.kept(50, s64) && p.settled(50) && p.pipelines() == 2 && p.has(1, s64), "the next run knows it");
    }
    check(!PipelinePack().open("/nonexistent/dir/x.pack"), "a path that cannot be made");
    // Several builders and a reader.
    {
        PipelinePack p;
        p.open(path);
        std::vector<std::thread> t;
        for (int i = 0; i < 4; ++i) {
            t.emplace_back([&p, i, s64] {
                for (uint64_t k = 0; k < 100; ++k) {
                    const uint64_t key = 1000 + static_cast<uint64_t>(i) * 100 + k;
                    p.begin(key);
                    p.add(key, s64, bytes(200 + k, static_cast<uint8_t>(key)));
                }
            });
        }
        t.emplace_back([&p, s64] {
            for (int i = 0; i < 400; ++i) (void)p.read(1000 + static_cast<uint64_t>(i), s64);
        });
        for (auto& x : t) x.join();
        bool all = true;
        for (uint64_t k = 1000; k < 1400; ++k) all = all && p.read(k, s64) == bytes(200 + (k % 100), static_cast<uint8_t>(k));
        check(all && p.pipelines() == 402, "four threads add at once");
    }
    ::unlink(path.c_str());
}
}  // namespace

int main() {
    test_names();
    test_group_size();
    test_pack("/tmp/mlr_particles_test_" + std::to_string(::getpid()) + ".pack");
    std::printf(g_failed ? "%d FAILED\n" : "all passed\n", g_failed);
    return g_failed ? 1 : 0;
}
