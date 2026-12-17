#!/usr/bin/env python3
"""Equivalence test of the FSR 4 conv kernel (runtime/graphics/nn/shaders/nn_conv.comp, "v2") on the PC.

What it checks, on the SPIR-V the runtime ships (runtime/graphics/nn/shaders/*.spv.inc):
  1. the specialization constant ids of nn_conv_{dot,plain} are 0..11 (nn_vk.cpp ConvSpec);
  2. on a Vulkan GPU of this PC (vulkan-1.dll through ctypes, no extra packages), for every test layer:
       - the reference kernel nn_conv_ref.comp (the 0.1.88 kernel) against a numpy model of the conv (the same int32
         sums; the float epilogue may differ in the last bit where the driver fuses a multiply-add: counted, at most 1);
       - nn_conv.comp, dot and plain builds, with the specialization nn_vk.cpp picks (conv_spec, mirrored below) AND
         every other valid one (output words per invocation, weights / input tile in shared memory or not) against the
         reference kernel: bit for bit, 0 differing words required;
  3. the GPU time of the benchmark network's layers (make_benchmark in nn_vk.cpp) at 1280x720: reference kernel against
     v2 (this PC's GPU, not the phone's: an indication of the gain only).

    python tests\\test_nn\\run_nn_conv_test.py            all of it
    python tests\\test_nn\\run_nn_conv_test.py --quick    the chosen specializations only (no sweep), no timing

Exit code 0 = everything identical. Without a Vulkan device only step 1 runs (exit 2: not checked).
Run after any change of nn_conv.comp / nn_conv_ref.comp / conv_spec in nn_vk.cpp (and tools/build_nn_shaders.py first).
"""

from __future__ import annotations

import ctypes as C
import math
import struct
import sys
import time
from pathlib import Path

import numpy as np

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import host_load  # noqa: E402

SHADERS = ROOT / "runtime" / "graphics" / "nn" / "shaders"
SHARED_BUDGET = 16384  # nn_vk.cpp kSharedBudget (Vulkan's minimum maxComputeSharedMemorySize is 16384 too)
SPEC_FIELDS = ["k", "stride", "up0", "cin0_4", "cin1_4", "cout_4", "ob", "relu", "wsh", "tile", "sw_n", "st_n"]


def load_spv(name: str) -> bytes:
    text = (SHADERS / f"{name}.spv.inc").read_text(encoding="ascii")
    words = [int(t, 16) for t in text.replace("\n", "").split(",") if t.strip()]
    return struct.pack(f"<{len(words)}I", *words)


def spec_ids(spv: bytes) -> set[int]:
    words = struct.unpack(f"<{len(spv) // 4}I", spv)
    ids, i = set(), 5
    while i < len(words):
        n, op = words[i] >> 16, words[i] & 0xFFFF
        if op == 71 and n >= 4 and words[i + 2] == 1:  # OpDecorate <id> SpecId <n>
            ids.add(words[i + 3])
        i += max(n, 1)
    return ids


# --- layers ------------------------------------------------------------------------------------------------------------
class Layer:
    """One conv as nn_vk.cpp sees it: tensors' channels / divisors, k, stride, relu; derived as check_graph does."""

    def __init__(self, name, W, H, c0, d0, c1, d1, cout, dout, k, stride, relu, s0=1 / 32, s1=1 / 40, so=1 / 32):
        self.name, self.W, self.H = name, W, H
        self.c0, self.d0, self.c1, self.d1, self.cout, self.dout = c0, d0, c1, d1, cout, dout
        self.k, self.stride, self.relu = k, stride, relu
        self.s0, self.s1 = s0, (s1 if c1 else 0.0)
        self.so = so
        gd = dout // stride
        assert dout % stride == 0 and (d0 == gd or d0 == 2 * gd) and (c1 == 0 or d1 == gd)
        self.up0 = d0 // gd
        cdiv = lambda a, b: (a + b - 1) // b  # noqa: E731
        self.in_size = (cdiv(W, d0), cdiv(H, d0))
        self.grid = (cdiv(W, gd), cdiv(H, gd))
        self.out_size = (cdiv(W, dout), cdiv(H, dout))
        self.cin = c0 + c1

    def macs(self) -> int:
        return self.out_size[0] * self.out_size[1] * self.cout * self.k * self.k * self.cin


def conv_spec(L: Layer, budget: int = SHARED_BUDGET) -> dict:
    """Mirror of nn_vk.cpp conv_spec: change both."""
    s = dict(k=L.k, stride=L.stride, up0=L.up0, cin0_4=L.c0 // 4, cin1_4=L.c1 // 4, cout_4=L.cout // 4, relu=L.relu)
    cin_4, kk = s["cin0_4"] + s["cin1_4"], L.k * L.k
    max_ob = 4 if s["cin1_4"] > 0 else 8
    ob = max(d for d in range(1, max_ob + 1) if s["cout_4"] % d == 0)
    wbytes = lambda o: 16 * o * kk * cin_4  # noqa: E731
    ob_sh = ob
    while ob_sh > 1 and wbytes(ob_sh) > budget:
        ob_sh -= 1
        while s["cout_4"] % ob_sh != 0:
            ob_sh -= 1
    s["wsh"] = 1 if wbytes(ob_sh) <= budget else 0
    s["ob"] = ob_sh if s["wsh"] else ob
    tw = 7 * L.stride + L.k
    tbytes = 4 * tw * tw * cin_4
    s["tile"] = 1 if L.k == 3 and (wbytes(s["ob"]) if s["wsh"] else 0) + tbytes <= budget else 0
    s["sw_n"] = s["ob"] * kk * cin_4 if s["wsh"] else 1
    s["st_n"] = tw * tw * cin_4 if s["tile"] else 1
    return s


def all_specs(L: Layer) -> list[dict]:
    """Every specialization the shader accepts for L within the budget."""
    base = conv_spec(L)
    out = []
    cin_4, kk, tw = base["cin0_4"] + base["cin1_4"], L.k * L.k, 7 * L.stride + L.k
    for ob in [d for d in range(1, 9) if base["cout_4"] % d == 0]:
        for wsh in (0, 1):
            for tile in (0, 1):
                shared = (16 * ob * kk * cin_4 if wsh else 0) + (4 * tw * tw * cin_4 if tile else 0)
                if shared > SHARED_BUDGET:
                    continue
                s = dict(base, ob=ob, wsh=wsh, tile=tile, sw_n=ob * kk * cin_4 if wsh else 1,
                         st_n=tw * tw * cin_4 if tile else 1)
                out.append(s)
    return out


def benchmark_layers(W: int, H: int) -> list[Layer]:
    """make_benchmark of nn_vk.cpp: tensors (channels, div) and layers (in0, in1, out, k, stride, relu)."""
    t = [(4, 1), (16, 2), (32, 4), (32, 4), (32, 4), (16, 2), (8, 1), (4, 1)]
    spec = [(0, None, 1, 3, 2, 1), (1, None, 2, 3, 2, 1), (2, None, 3, 3, 1, 1), (3, None, 4, 3, 1, 1),
            (4, 1, 5, 3, 1, 1), (5, 0, 6, 3, 1, 1), (6, None, 7, 1, 1, 0)]
    out = []
    for i, (a, b, o, k, s, r) in enumerate(spec):
        c1, d1 = (t[b] if b is not None else (0, 1))
        out.append(Layer(f"bench L{i}", W, H, t[a][0], t[a][1], c1, d1, t[o][0], t[o][1], k, s, r))
    return out


def synthetic_layers() -> list[Layer]:
    return [
        Layer("64->64 k3 (weights shrink ob)", 61, 37, 64, 1, 0, 1, 64, 1, 3, 1, 1),
        Layer("128 up2 + 128 -> 64 k3", 45, 29, 128, 2, 128, 1, 64, 1, 3, 1, 1),
        Layer("256 + 256 -> 16 k3 (weights do not fit)", 23, 19, 256, 1, 256, 1, 16, 1, 3, 1, 0),
        Layer("32 -> 16 k1 s2", 50, 31, 32, 1, 0, 1, 16, 2, 1, 2, 1),
        Layer("16 up2 + 8 -> 12 k1", 39, 27, 16, 2, 8, 1, 12, 1, 1, 1, 0),
        Layer("24 up2 + 20 -> 28 k3 s2", 71, 53, 24, 4, 20, 2, 28, 4, 3, 2, 1),
        Layer("4 -> 4 k3 (tiny)", 9, 7, 4, 1, 0, 1, 4, 1, 3, 1, 0),
    ]


class LayerData:
    def __init__(self, L: Layer, rng: np.random.Generator):
        iw, ih = L.in_size
        gw, gh = L.grid
        self.in0 = rng.integers(-127, 128, size=(ih, iw, L.c0), dtype=np.int8)
        self.in1 = rng.integers(-127, 128, size=(gh, gw, max(L.c1, 4)), dtype=np.int8)
        self.w = rng.integers(-127, 128, size=(L.cout, L.k, L.k, L.cin), dtype=np.int8)
        fan = L.k * L.k * L.cin
        ws = 0.5 * 127 * L.so / (127 * 127 * math.sqrt(fan) * L.s0)
        self.sb = np.zeros((L.cout, 2), dtype=np.float32)
        self.sb[:, 0] = ws * rng.uniform(0.5, 1.5, size=L.cout)
        self.sb[:, 1] = rng.uniform(-0.3, 0.3, size=L.cout) * 127 * L.so


def cpu_reference(L: Layer, D: LayerData) -> np.ndarray:
    """numpy model of the conv: int64 sums (exact), the epilogue in float32 as the shader writes it."""
    gw, gh = L.grid
    ow, oh = L.out_size
    iw, ih = L.in_size
    r = L.k // 2
    ys = np.minimum(np.arange(gh) // L.up0, ih - 1)
    xs = np.minimum(np.arange(gw) // L.up0, iw - 1)
    x0 = D.in0[ys][:, xs].astype(np.int64)
    parts = [(x0, D.w[..., :L.c0].astype(np.int64))]
    if L.c1:
        parts.append((D.in1[..., :L.c1].astype(np.int64), D.w[..., L.c0:].astype(np.int64)))
    accs = []
    for x, w in parts:
        need_h, need_w = L.stride * (oh - 1) + L.k, L.stride * (ow - 1) + L.k
        xp = np.zeros((max(need_h, gh + r), max(need_w, gw + r), x.shape[2]), dtype=np.int64)
        xp[r:r + gh, r:r + gw] = x
        acc = np.zeros((oh, ow, L.cout), dtype=np.int64)
        for ky in range(L.k):
            for kx in range(L.k):
                xs_ = xp[ky:ky + L.stride * (oh - 1) + 1:L.stride, kx:kx + L.stride * (ow - 1) + 1:L.stride]
                acc += np.einsum("yxc,oc->yxo", xs_, w[:, ky, kx, :])
        accs.append(acc)
    acc0 = accs[0].astype(np.float32)
    acc1 = accs[1].astype(np.float32) if L.c1 else np.zeros_like(acc0)
    f = np.float32
    v = (acc0 * f(L.s0) + acc1 * f(L.s1)) * D.sb[:, 0] + D.sb[:, 1]
    if L.relu:
        v = np.maximum(v, f(0))
    q = np.clip(np.rint(v * f(1.0 / L.so)), -127, 127).astype(np.int8)
    return q


# --- a minimal Vulkan compute harness (ctypes) -------------------------------------------------------------------------
P = C.c_void_p
U32, U64, I32, F32, SZ = C.c_uint32, C.c_uint64, C.c_int32, C.c_float, C.c_size_t


def S(name, fields):
    return type(name, (C.Structure,), {"_fields_": fields})


AppInfo = S("AppInfo", [("sType", U32), ("pNext", P), ("pApplicationName", C.c_char_p), ("applicationVersion", U32),
                        ("pEngineName", C.c_char_p), ("engineVersion", U32), ("apiVersion", U32)])
InstanceCI = S("InstanceCI", [("sType", U32), ("pNext", P), ("flags", U32), ("pApplicationInfo", C.POINTER(AppInfo)),
                              ("enabledLayerCount", U32), ("ppEnabledLayerNames", P), ("enabledExtensionCount", U32),
                              ("ppEnabledExtensionNames", P)])
QueueFamily = S("QueueFamily", [("queueFlags", U32), ("queueCount", U32), ("timestampValidBits", U32),
                                ("g", U32 * 3)])
DeviceQueueCI = S("DeviceQueueCI", [("sType", U32), ("pNext", P), ("flags", U32), ("queueFamilyIndex", U32),
                                    ("queueCount", U32), ("pQueuePriorities", C.POINTER(F32))])
DeviceCI = S("DeviceCI", [("sType", U32), ("pNext", P), ("flags", U32), ("queueCreateInfoCount", U32),
                          ("pQueueCreateInfos", C.POINTER(DeviceQueueCI)), ("enabledLayerCount", U32),
                          ("ppEnabledLayerNames", P), ("enabledExtensionCount", U32), ("ppEnabledExtensionNames", P),
                          ("pEnabledFeatures", P)])
Vk13Features = S("Vk13Features", [("sType", U32), ("pNext", P)] + [(f"b{i}", U32) for i in range(15)])
Features2 = S("Features2", [("sType", U32), ("pNext", P), ("features", U32 * 55)])
MemType = S("MemType", [("propertyFlags", U32), ("heapIndex", U32)])
MemHeap = S("MemHeap", [("size", U64), ("flags", U32)])
MemProps = S("MemProps", [("memoryTypeCount", U32), ("memoryTypes", MemType * 32), ("memoryHeapCount", U32),
                          ("memoryHeaps", MemHeap * 16)])
BufferCI = S("BufferCI", [("sType", U32), ("pNext", P), ("flags", U32), ("size", U64), ("usage", U32),
                          ("sharingMode", U32), ("queueFamilyIndexCount", U32), ("pQueueFamilyIndices", P)])
MemReq = S("MemReq", [("size", U64), ("alignment", U64), ("memoryTypeBits", U32)])
MemAllocInfo = S("MemAllocInfo", [("sType", U32), ("pNext", P), ("allocationSize", U64), ("memoryTypeIndex", U32)])
ShaderModuleCI = S("ShaderModuleCI", [("sType", U32), ("pNext", P), ("flags", U32), ("codeSize", SZ), ("pCode", P)])
DSLBinding = S("DSLBinding", [("binding", U32), ("descriptorType", U32), ("descriptorCount", U32),
                              ("stageFlags", U32), ("pImmutableSamplers", P)])
DSLCI = S("DSLCI", [("sType", U32), ("pNext", P), ("flags", U32), ("bindingCount", U32),
                    ("pBindings", C.POINTER(DSLBinding))])
PushRange = S("PushRange", [("stageFlags", U32), ("offset", U32), ("size", U32)])
PipelineLayoutCI = S("PipelineLayoutCI", [("sType", U32), ("pNext", P), ("flags", U32), ("setLayoutCount", U32),
                                          ("pSetLayouts", C.POINTER(P)), ("pushConstantRangeCount", U32),
                                          ("pPushConstantRanges", C.POINTER(PushRange))])
SpecEntry = S("SpecEntry", [("constantID", U32), ("offset", U32), ("size", SZ)])
SpecInfo = S("SpecInfo", [("mapEntryCount", U32), ("pMapEntries", C.POINTER(SpecEntry)), ("dataSize", SZ),
                          ("pData", P)])
StageCI = S("StageCI", [("sType", U32), ("pNext", P), ("flags", U32), ("stage", U32), ("module", P),
                        ("pName", C.c_char_p), ("pSpecializationInfo", C.POINTER(SpecInfo))])
ComputePipelineCI = S("ComputePipelineCI", [("sType", U32), ("pNext", P), ("flags", U32), ("stage", StageCI),
                                            ("layout", P), ("basePipelineHandle", P), ("basePipelineIndex", I32)])
PoolSize = S("PoolSize", [("type", U32), ("descriptorCount", U32)])
DescPoolCI = S("DescPoolCI", [("sType", U32), ("pNext", P), ("flags", U32), ("maxSets", U32),
                              ("poolSizeCount", U32), ("pPoolSizes", C.POINTER(PoolSize))])
DescSetAI = S("DescSetAI", [("sType", U32), ("pNext", P), ("descriptorPool", P), ("descriptorSetCount", U32),
                            ("pSetLayouts", C.POINTER(P))])
DescBufferInfo = S("DescBufferInfo", [("buffer", P), ("offset", U64), ("range", U64)])
WriteDescSet = S("WriteDescSet", [("sType", U32), ("pNext", P), ("dstSet", P), ("dstBinding", U32),
                                  ("dstArrayElement", U32), ("descriptorCount", U32), ("descriptorType", U32),
                                  ("pImageInfo", P), ("pBufferInfo", C.POINTER(DescBufferInfo)),
                                  ("pTexelBufferView", P)])
CmdPoolCI = S("CmdPoolCI", [("sType", U32), ("pNext", P), ("flags", U32), ("queueFamilyIndex", U32)])
CmdBufAI = S("CmdBufAI", [("sType", U32), ("pNext", P), ("commandPool", P), ("level", U32),
                          ("commandBufferCount", U32)])
CmdBufBI = S("CmdBufBI", [("sType", U32), ("pNext", P), ("flags", U32), ("pInheritanceInfo", P)])
SubmitInfo = S("SubmitInfo", [("sType", U32), ("pNext", P), ("waitSemaphoreCount", U32), ("pWaitSemaphores", P),
                              ("pWaitDstStageMask", P), ("commandBufferCount", U32),
                              ("pCommandBuffers", C.POINTER(P)), ("signalSemaphoreCount", U32),
                              ("pSignalSemaphores", P)])
MemBarrier = S("MemBarrier", [("sType", U32), ("pNext", P), ("srcAccessMask", U32), ("dstAccessMask", U32)])

STORAGE_BUFFER = 7
COMPUTE = 0x20
HOST_VISIBLE_COHERENT = 0x2 | 0x4


class Vk:
    def __init__(self):
        self.lib = C.WinDLL("vulkan-1.dll") if sys.platform == "win32" else C.CDLL("libvulkan.so.1")
        app = AppInfo(0, None, b"machlator-nn-test", 1, b"none", 1, (1 << 22) | (3 << 12))
        ici = InstanceCI(1, None, 0, C.pointer(app), 0, None, 0, None)
        self.inst = P()
        self.ok(self.f("vkCreateInstance")(C.byref(ici), None, C.byref(self.inst)), "vkCreateInstance")
        n = U32()
        self.f("vkEnumeratePhysicalDevices")(self.inst, C.byref(n), None)
        devs = (P * n.value)()
        self.f("vkEnumeratePhysicalDevices")(self.inst, C.byref(n), devs)
        if n.value == 0:
            raise RuntimeError("no Vulkan device")
        best = None
        for d in devs:
            props = (C.c_uint8 * 4096)()
            self.f("vkGetPhysicalDeviceProperties")(P(d), props)
            api, dtype = struct.unpack_from("<I", props, 0)[0], struct.unpack_from("<I", props, 16)[0]
            name = bytes(props[20:276]).split(b"\0")[0].decode(errors="replace")
            rank = {2: 0, 1: 1}.get(dtype, 2)
            if best is None or rank < best[0]:
                best = (rank, P(d), name, api)
        _, self.pd, self.name, api = best
        n = U32()
        self.f("vkGetPhysicalDeviceQueueFamilyProperties")(self.pd, C.byref(n), None)
        qf = (QueueFamily * n.value)()
        self.f("vkGetPhysicalDeviceQueueFamilyProperties")(self.pd, C.byref(n), qf)
        self.qfam = next(i for i in range(n.value) if qf[i].queueFlags & 0x2)
        f13 = Vk13Features(53, None)
        f2 = Features2(1000059000, C.cast(C.pointer(f13), P))
        self.dot = False
        if (api >> 12) >= ((1 << 10) | 3):  # 1.3
            self.f("vkGetPhysicalDeviceFeatures2")(self.pd, C.byref(f2))
            self.dot = bool(f13.b13)
        en13 = Vk13Features(53, None)
        en13.b13 = 1 if self.dot else 0
        prio = F32(1.0)
        qci = DeviceQueueCI(2, None, 0, self.qfam, 1, C.pointer(prio))
        dci = DeviceCI(3, C.cast(C.pointer(en13), P) if self.dot else None, 0, 1, C.pointer(qci), 0, None, 0, None,
                       None)
        self.dev = P()
        self.ok(self.f("vkCreateDevice")(self.pd, C.byref(dci), None, C.byref(self.dev)), "vkCreateDevice")
        self.queue = P()
        self.f("vkGetDeviceQueue")(self.dev, self.qfam, 0, C.byref(self.queue))
        self.mp = MemProps()
        self.f("vkGetPhysicalDeviceMemoryProperties")(self.pd, C.byref(self.mp))
        binds = (DSLBinding * 5)(*[DSLBinding(i, STORAGE_BUFFER, 1, COMPUTE, None) for i in range(5)])
        self.dsl = P()
        self.ok(self.f("vkCreateDescriptorSetLayout")(self.dev, C.byref(DSLCI(32, None, 0, 5, binds)), None,
                                                       C.byref(self.dsl)), "dsl")
        pr = PushRange(COMPUTE, 0, 64)
        self.layout = P()
        self.ok(self.f("vkCreatePipelineLayout")(self.dev, C.byref(PipelineLayoutCI(30, None, 0, 1, C.pointer(self.dsl),
                                                                                    1, C.pointer(pr))), None,
                                                  C.byref(self.layout)), "pipeline layout")
        ps = PoolSize(STORAGE_BUFFER, 5 * 64)
        self.pool = P()
        self.ok(self.f("vkCreateDescriptorPool")(self.dev, C.byref(DescPoolCI(33, None, 1, 64, 1, C.pointer(ps))),
                                                  None, C.byref(self.pool)), "descriptor pool")  # FREE_DESCRIPTOR_SET
        self.cpool = P()
        self.ok(self.f("vkCreateCommandPool")(self.dev, C.byref(CmdPoolCI(39, None, 2, self.qfam)), None,
                                               C.byref(self.cpool)), "command pool")  # RESET_COMMAND_BUFFER
        self.cmd = P()
        self.ok(self.f("vkAllocateCommandBuffers")(self.dev, C.byref(CmdBufAI(40, None, self.cpool, 0, 1)),
                                                    C.byref(self.cmd)), "command buffer")
        self.modules: dict[str, P] = {}

    def f(self, name):
        return getattr(self.lib, name)

    @staticmethod
    def ok(res, what):
        if res != 0:
            raise RuntimeError(f"{what} failed: VkResult {res}")

    def buffer(self, nbytes: int):
        nbytes = max(16, (nbytes + 15) // 16 * 16)
        b = P()
        self.ok(self.f("vkCreateBuffer")(self.dev, C.byref(BufferCI(12, None, 0, nbytes, 0x20, 0, 0, None)), None,
                                          C.byref(b)), "vkCreateBuffer")
        req = MemReq()
        self.f("vkGetBufferMemoryRequirements")(self.dev, b, C.byref(req))
        cand = [i for i in range(self.mp.memoryTypeCount) if req.memoryTypeBits & (1 << i)
                and (self.mp.memoryTypes[i].propertyFlags & HOST_VISIBLE_COHERENT) == HOST_VISIBLE_COHERENT]
        # Device-local and host-visible first (a discrete GPU's BAR / a phone's only memory): system memory over PCIe
        # would make the timings mostly bus time.
        cand.sort(key=lambda i: 0 if self.mp.memoryTypes[i].propertyFlags & 0x1 else 1)
        mem = P()
        res = -1
        for idx in cand:
            res = self.f("vkAllocateMemory")(self.dev, C.byref(MemAllocInfo(5, None, req.size, idx)), None,
                                             C.byref(mem))
            if res == 0:
                break
        self.ok(res, "vkAllocateMemory")
        self.ok(self.f("vkBindBufferMemory")(self.dev, b, mem, U64(0)), "vkBindBufferMemory")
        ptr = P()
        self.ok(self.f("vkMapMemory")(self.dev, mem, U64(0), U64(req.size), 0, C.byref(ptr)), "vkMapMemory")
        arr = np.ctypeslib.as_array((C.c_uint8 * nbytes).from_address(ptr.value))
        return (b, mem, arr)

    def free_buffer(self, buf):
        b, mem, _ = buf
        self.f("vkDestroyBuffer")(self.dev, b, None)
        self.f("vkFreeMemory")(self.dev, mem, None)

    def module(self, name: str) -> P:
        if name not in self.modules:
            code = load_spv(name)
            cbuf = C.create_string_buffer(code, len(code))
            m = P()
            self.ok(self.f("vkCreateShaderModule")(self.dev, C.byref(ShaderModuleCI(16, None, 0, len(code),
                                                                                     C.cast(cbuf, P))), None,
                                                    C.byref(m)), f"shader module {name}")
            self.modules[name] = m
        return self.modules[name]

    def pipeline(self, name: str, spec: dict | None) -> P:
        si = None
        if spec is not None:
            data = (I32 * len(SPEC_FIELDS))(*[spec[k] for k in SPEC_FIELDS])
            entries = (SpecEntry * len(SPEC_FIELDS))(*[SpecEntry(i, 4 * i, 4) for i in range(len(SPEC_FIELDS))])
            si = SpecInfo(len(SPEC_FIELDS), entries, 4 * len(SPEC_FIELDS), C.cast(data, P))
            self._keep = (data, entries)
        stage = StageCI(18, None, 0, COMPUTE, self.module(name), b"main", C.pointer(si) if si else None)
        p = P()
        self.ok(self.f("vkCreateComputePipelines")(self.dev, None, 1, C.byref(ComputePipelineCI(29, None, 0, stage,
                                                                                               self.layout, None, -1)),
                                                    None, C.byref(p)), f"pipeline {name} {spec}")
        return p

    def destroy_pipeline(self, p: P):
        self.f("vkDestroyPipeline")(self.dev, p, None)

    def set_for(self, bufs) -> P:
        s = P()
        self.ok(self.f("vkAllocateDescriptorSets")(self.dev, C.byref(DescSetAI(34, None, self.pool, 1,
                                                                                C.pointer(self.dsl))), C.byref(s)),
                "descriptor set")
        infos = (DescBufferInfo * 5)(*[DescBufferInfo(b[0], 0, 0xFFFFFFFFFFFFFFFF) for b in bufs])
        writes = (WriteDescSet * 5)(*[WriteDescSet(35, None, s, i, 0, 1, STORAGE_BUFFER, None,
                                                   C.pointer(infos[i]), None) for i in range(5)])
        self.f("vkUpdateDescriptorSets")(self.dev, 5, writes, 0, None)
        return s

    def free_set(self, s: P):
        self.f("vkFreeDescriptorSets")(self.dev, self.pool, 1, C.byref(s))

    def run(self, pipe: P, dset: P, push: bytes, groups, repeat: int = 1) -> float:
        """Records `repeat` dispatches (barriers between), submits, waits; returns seconds per dispatch (wall)."""
        self.f("vkResetCommandBuffer")(self.cmd, 0)
        self.ok(self.f("vkBeginCommandBuffer")(self.cmd, C.byref(CmdBufBI(42, None, 1, None))), "begin")
        self.f("vkCmdBindPipeline")(self.cmd, 1, pipe)
        self.f("vkCmdBindDescriptorSets")(self.cmd, 1, self.layout, 0, 1, C.byref(dset), 0, None)
        pbuf = C.create_string_buffer(push, len(push))
        self.f("vkCmdPushConstants")(self.cmd, self.layout, COMPUTE, 0, len(push), pbuf)
        mb = MemBarrier(46, None, 0x40, 0x20 | 0x40)
        for _ in range(repeat):
            self.f("vkCmdDispatch")(self.cmd, *groups)
            self.f("vkCmdPipelineBarrier")(self.cmd, 0x800, 0x800, 0, 1, C.byref(mb), 0, None, 0, None)
        self.ok(self.f("vkEndCommandBuffer")(self.cmd), "end")
        cmds = (P * 1)(self.cmd)
        si = SubmitInfo(4, None, 0, None, None, 1, cmds, 0, None)
        t = time.perf_counter()
        self.ok(self.f("vkQueueSubmit")(self.queue, 1, C.byref(si), None), "submit")
        self.ok(self.f("vkQueueWaitIdle")(self.queue), "wait")
        return (time.perf_counter() - t) / repeat


def push_bytes(L: Layer) -> bytes:
    return struct.pack("<6i7i3f", *L.in_size, *L.grid, *L.out_size, L.c0 // 4, L.c1 // 4, L.cout // 4, L.k, L.stride,
                       L.up0, L.relu, L.s0, L.s1, 1.0 / L.so)


class GpuLayer:
    """Buffers and descriptor set of one test layer."""

    def __init__(self, vk: Vk, L: Layer, D: LayerData):
        self.vk, self.L = vk, L
        self.b_in0 = vk.buffer(D.in0.nbytes)
        self.b_in1 = vk.buffer(D.in1.nbytes)
        self.b_w = vk.buffer(D.w.nbytes)
        self.b_sb = vk.buffer(D.sb.nbytes)
        ow, oh = L.out_size
        self.out_bytes = ow * oh * L.cout
        self.b_out = vk.buffer(self.out_bytes)
        for b, a in ((self.b_in0, D.in0), (self.b_in1, D.in1), (self.b_w, D.w), (self.b_sb, D.sb)):
            b[2][:a.nbytes] = np.frombuffer(a.tobytes(), dtype=np.uint8)
        self.set = vk.set_for([self.b_in0, self.b_in1, self.b_w, self.b_sb, self.b_out])

    def run(self, pipe, z: int, repeat: int = 1) -> tuple[np.ndarray, float]:
        ow, oh = self.L.out_size
        self.b_out[2][:] = 0xCD  # a value no kernel writes everywhere
        t = self.vk.run(pipe, self.set, push_bytes(self.L), ((ow + 7) // 8, (oh + 7) // 8, z), repeat)
        return self.b_out[2][:self.out_bytes].copy().view(np.int8).reshape(oh, ow, self.L.cout), t

    def free(self):
        self.vk.free_set(self.set)
        for b in (self.b_in0, self.b_in1, self.b_w, self.b_sb, self.b_out):
            self.vk.free_buffer(b)


def check_layer(vk: Vk, L: Layer, rng, sweep: bool, paths: list[str]) -> tuple[int, int]:
    """Returns (failures, configurations checked)."""
    D = LayerData(L, rng)
    G = GpuLayer(vk, L, D)
    fails = checked = 0
    try:
        ref_pipe = vk.pipeline("nn_conv_ref", None)
        ref, _ = G.run(ref_pipe, L.cout // 4)
        vk.destroy_pipeline(ref_pipe)
        cpu = cpu_reference(L, D)
        d = np.abs(ref.astype(np.int16) - cpu.astype(np.int16))
        if d.max() > 1:
            print(f"  FAIL {L.name}: the reference kernel differs from the numpy model by up to {d.max()}")
            fails += 1
        cpu_note = f"ref vs numpy: {int((d != 0).sum())} of {d.size} values off by 1 (float epilogue)" if d.any() \
            else "ref == numpy"
        chosen = conv_spec(L)
        specs = all_specs(L) if sweep else [chosen]
        assert chosen in all_specs(L) or not chosen["wsh"] and not chosen["tile"]
        for path in paths:
            for s in specs:
                p = vk.pipeline(f"nn_conv_{path}", s)
                out, _ = G.run(p, s["cout_4"] // s["ob"])
                vk.destroy_pipeline(p)
                checked += 1
                bad = int((out.view(np.uint8).reshape(-1, 4) != ref.view(np.uint8).reshape(-1, 4)).any(axis=1).sum())
                if bad:
                    fails += 1
                    print(f"  FAIL {L.name} {path} ob {s['ob']} wsh {s['wsh']} tile {s['tile']}: {bad} words differ")
        print(f"  {L.name}: grid {L.grid[0]}x{L.grid[1]} -> {L.out_size[0]}x{L.out_size[1]}, chosen ob {chosen['ob']} "
              f"wsh {chosen['wsh']} tile {chosen['tile']}; {len(specs)} spec(s) x {len(paths)} path(s) "
              f"{'identical' if not fails else 'FAILED'}; {cpu_note}")
    finally:
        G.free()
    return fails, checked


def time_benchmark(vk: Vk, W: int, H: int, paths: list[str], rng) -> None:
    print(f"\nGPU time of the benchmark network's layers at {W}x{H} on {vk.name} (wall clock, 5 dispatches each):")
    tot = {"ref": 0.0, **{p: 0.0 for p in paths}}
    macs = 0
    for L in benchmark_layers(W, H):
        D = LayerData(L, rng)
        G = GpuLayer(vk, L, D)
        try:
            row = []
            rp = vk.pipeline("nn_conv_ref", None)
            G.run(rp, L.cout // 4)
            _, t = G.run(rp, L.cout // 4, repeat=5)
            vk.destroy_pipeline(rp)
            tot["ref"] += t
            row.append(f"ref {t * 1e3:7.3f} ms")
            s = conv_spec(L)
            for path in paths:
                p = vk.pipeline(f"nn_conv_{path}", s)
                G.run(p, s["cout_4"] // s["ob"])
                _, t2 = G.run(p, s["cout_4"] // s["ob"], repeat=5)
                vk.destroy_pipeline(p)
                tot[path] += t2
                row.append(f"v2 {path} {t2 * 1e3:7.3f} ms (x{t / t2:5.1f})")
            macs += L.macs()
            print(f"  {L.name:9s} {L.macs() / 1e9:6.3f} GMAC  " + "  ".join(row))
        finally:
            G.free()
    print(f"  total {macs / 1e9:.2f} GMAC: ref {tot['ref'] * 1e3:.2f} ms; " +
          "; ".join(f"v2 {p} {tot[p] * 1e3:.2f} ms (x{tot['ref'] / tot[p]:.1f})" for p in paths))


def main() -> int:
    host_load.be_gentle()
    quick = "--quick" in sys.argv
    failures = 0
    for name in ("nn_conv_dot", "nn_conv_plain"):
        ids = spec_ids(load_spv(name))
        if ids != set(range(len(SPEC_FIELDS))):
            print(f"FAIL {name}: specialization ids {sorted(ids)}, nn_vk.cpp gives 0..{len(SPEC_FIELDS) - 1}")
            failures += 1
    print(f"specialization ids of nn_conv_dot / nn_conv_plain: {'ok' if not failures else 'MISMATCH'}")
    try:
        vk = Vk()
    except (OSError, RuntimeError, StopIteration) as e:
        print(f"no Vulkan on this PC ({e}): the kernels were not run")
        return 1 if failures else 2
    paths = (["dot"] if vk.dot else []) + ["plain"]
    print(f"Vulkan device: {vk.name}; paths: {', '.join(paths)}"
          f"{'' if vk.dot else ' (no shaderIntegerDotProduct: dot not checked)'}")
    rng = np.random.default_rng(20261206)
    checked = 0
    print("\nbenchmark network layers at 77x45 (odd sizes: partial workgroups and tiles at the edges):")
    for L in benchmark_layers(77, 45):
        f, c = check_layer(vk, L, rng, not quick, paths)
        failures += f
        checked += c
    print("\nsynthetic layers (concat, upsampling, stride 2, k1, weights too big for shared memory):")
    for L in synthetic_layers():
        f, c = check_layer(vk, L, rng, not quick, paths)
        failures += f
        checked += c
    print("\nbenchmark network layers at 1280x720 (the specializations nn_vk.cpp picks):")
    for L in benchmark_layers(1280, 720):
        f, c = check_layer(vk, L, rng, False, paths)
        failures += f
        checked += c
    if not quick:
        time_benchmark(vk, 1280, 720, paths, rng)
    print(f"\n{checked} kernel configurations against the reference kernel: "
          f"{'all identical bit for bit' if not failures else f'{failures} FAILED'}")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
