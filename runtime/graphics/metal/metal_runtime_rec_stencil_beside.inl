// metal_runtime.cpp, part: passes whose stencil attachment is another texture than their depth attachment. Included by
// metal_runtime.cpp inside its anonymous namespace, before the render encoder.
//
// Metal takes the two from different textures, Vulkan has one attachment for both. Shadow of the Tomb Raider draws some 36 passes a
// frame that way, two Depth32Float_Stencil8 textures of one size, and marks with the stencil what its light kernels read later.
// Up to 0.7.0 the stencil was left out: never cleared, tested against whatever lay in the depth texture, never written.
//
// Now the stencil half of the depth texture's image stands in for the stencil texture's: the passes load, clear and store it there.
// Each of the two textures knows the pair it is in (stencil_place), so a pass that loads copies the stencil in first only when it is
// not there already. It is copied back behind the last of the passes that follow one another on the pair, before whatever the command
// buffer records next (CmdHandle::beside): only for a stencil texture that somebody has asked for in another way, by a view of its
// stencil or as another pass's attachment (stencil_asked). The first time is a frame late.

namespace stencil_beside {

std::atomic<uint64_t> g_in{0}, g_back{0};

uint64_t key_of(const StencilPair& p) {
    uint64_t h = 1469598103934665603ULL;
    for (const uint64_t v : {reinterpret_cast<uint64_t>(p.depth->vk_img.image), reinterpret_cast<uint64_t>(p.stencil->vk_img.image),
                             static_cast<uint64_t>(p.depth_mip) << 32 | p.depth_layer, static_cast<uint64_t>(p.stencil_mip) << 32 | p.stencil_layer,
                             static_cast<uint64_t>(p.layers)}) {
        h = (h ^ v) * 1099511628211ULL;
        h ^= h >> 29;
    }
    return h ? h : 1;
}

// Whether the one can stand in for the other: images of one format, of one size there, with as many samples, that can be copied.
bool fits(const MlrMTLRenderPassColorAttachment* da, const MlrMTLRenderPassColorAttachment* sa, uint32_t layers, StencilPair& out) {
    MlrMTLTexture *const d = da->texture, *const s = sa->texture;
    const auto &di = d->vk_img, &si = s->vk_img;
    constexpr VkImageUsageFlags kCopied = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if (di.image == VK_NULL_HANDLE || si.image == VK_NULL_HANDLE || tex_root(d)->vk_img.format != tex_root(s)->vk_img.format ||
        di.format != si.format ||
        !vk_format_has_stencil(di.format) || di.samples != si.samples || di.depth > 1 || si.depth > 1 ||
        (tex_root(d)->vk_usage & kCopied) != kCopied || (tex_root(s)->vk_usage & kCopied) != kCopied) {
        return false;
    }
    StencilPair p;
    p.depth = d;
    p.stencil = s;
    p.depth_mip = d->view_base_mip + static_cast<uint32_t>(da->level);
    p.depth_layer = d->view_base_layer + static_cast<uint32_t>(da->slice);
    p.stencil_mip = s->view_base_mip + static_cast<uint32_t>(sa->level);
    p.stencil_layer = s->view_base_layer + static_cast<uint32_t>(sa->slice);
    if (p.depth_mip >= di.mip_levels || p.stencil_mip >= si.mip_levels || p.depth_layer >= di.array_layers || p.stencil_layer >= si.array_layers ||
        std::max(1u, di.width >> p.depth_mip) != std::max(1u, si.width >> p.stencil_mip) ||
        std::max(1u, di.height >> p.depth_mip) != std::max(1u, si.height >> p.stencil_mip)) {
        return false;
    }
    p.layers = std::min({std::max(1u, layers), di.array_layers - p.depth_layer, si.array_layers - p.stencil_layer});
    out = p;
    return true;
}

// in: the stencil texture's into the depth texture's image; else back. Outside a pass.
void copy(VkCommandBuffer cmd, const StencilPair& p, bool in) {
    MlrMTLTexture *const from = in ? p.stencil : p.depth, *const to = in ? p.depth : p.stencil;
    auto &fi = from->vk_img, &ti = to->vk_img;
    const VkImageLayout from_home = tex_home_layout(from), to_home = tex_home_layout(to);
    const VkImageAspectFlags all = vk_attachment_aspect(fi.format);
    {
        ScopedBarrierBatch both(cmd);
        cmd_transition_image(cmd, fi.image, all, fi.mip_levels, fi.array_layers, layout_now(fi), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        cmd_transition_image(cmd, ti.image, all, ti.mip_levels, ti.array_layers, layout_now(ti), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    }
    VkImageCopy c{};
    const VkImageSubresourceLayers d{VK_IMAGE_ASPECT_STENCIL_BIT, p.depth_mip, p.depth_layer, p.layers},
        s{VK_IMAGE_ASPECT_STENCIL_BIT, p.stencil_mip, p.stencil_layer, p.layers};
    c.srcSubresource = in ? s : d;
    c.dstSubresource = in ? d : s;
    c.extent = {std::max(1u, p.depth->vk_img.width >> p.depth_mip), std::max(1u, p.depth->vk_img.height >> p.depth_mip), 1};
    vkCmdCopyImage(cmd, fi.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, ti.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
    {
        ScopedBarrierBatch both(cmd);
        cmd_transition_image(cmd, fi.image, all, fi.mip_levels, fi.array_layers, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, from_home);
        cmd_transition_image(cmd, ti.image, all, ti.mip_levels, ti.array_layers, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, to_home);
    }
    set_layout(fi, from_home);
    set_layout(ti, to_home);
    (in ? g_in : g_back).fetch_add(1, std::memory_order_relaxed);
}

// A texture is a pass's stencil attachment by itself: what stood in another image is not asked for there any more.
void alone(MlrMTLTexture* t) {
    MlrMTLTexture* const root = tex_root(t);
    if (__atomic_load_n(&root->stencil_place, __ATOMIC_RELAXED) == 0) return;
    __atomic_store_n(&root->stencil_place, uint64_t{0}, __ATOMIC_RELAXED);
    __atomic_store_n(&root->stencil_asked, true, __ATOMIC_RELAXED);
}

// In front of a pass, outside the one before it: p.depth null for every pass without such a pair.
void begin_locked(MlrMTLCommandBuffer* cb, const StencilPair& p, uint64_t load_action) {
    if (!p.depth) {
        if (cb->cmd.beside) (void)static_cast<VkCommandBuffer>(cb->cmd);  // taking it copies back
        return;
    }
    const uint64_t key = key_of(p);
    if (cb->cmd.beside) {
        if (key_of(*cb->cmd.beside) == key) {
            cb->cmd.beside = nullptr;  // it goes on with the same: behind this pass then
        } else {
            (void)static_cast<VkCommandBuffer>(cb->cmd);
        }
    }
    MlrMTLTexture *const d = tex_root(p.depth), *const s = tex_root(p.stencil);
    const uint64_t d_was = __atomic_exchange_n(&d->stencil_place, key, __ATOMIC_RELAXED);
    const uint64_t s_was = __atomic_exchange_n(&s->stencil_place, key, __ATOMIC_RELAXED);
    // Used in two pairs, or the depth texture's image has gone to another one meanwhile: from here on it is always copied back.
    if ((s_was != 0 && s_was != key) || (s_was == key && d_was != key)) __atomic_store_n(&s->stencil_asked, true, __ATOMIC_RELAXED);
    if (load_action == 1 && (d_was != key || s_was != key)) copy(cb->cmd, p, true);
}

// The last thing of a pass's end.
void ended_locked(MlrMTLCommandBuffer* cb, const StencilPair& p) {
    if (!p.depth || !__atomic_load_n(&tex_root(p.stencil)->stencil_asked, __ATOMIC_RELAXED)) return;
    const uint64_t key = key_of(p);
    if (cb->beside_held != key) {  // both have to be there when the copy is recorded
        cb->beside_held = key;
        objc::retain_object(p.depth);
        objc::retain_object(p.stencil);
        adopt_cb_transient(cb, p.depth, false);
        adopt_cb_transient(cb, p.stencil, false);
    }
    cb->beside = p;
    cb->cmd.beside = &cb->beside;
}

}  // namespace stencil_beside

void stencil_beside_back(VkCommandBuffer cmd, const StencilPair& p) { stencil_beside::copy(cmd, p, false); }
