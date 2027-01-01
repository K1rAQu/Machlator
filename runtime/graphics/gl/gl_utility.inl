// GLU, the utility library inside OpenGL.framework, as far as games take it: matrices, places on the screen, mipmaps and texts.
// Without it gluPerspective did nothing and a game that sets its camera so showed nothing. Shapes (quadrics), curves and polygons
// with holes are not here. Part of gl_context.cpp.
namespace glu {

using Matrix = std::array<double, 16>;  // columns, as OpenGL has them
constexpr double kDegree = 0.017453292519943295;
constexpr int32_t kInvalidValue = 100901;

template <typename Fn>
Fn* gl(const char* name) { return reinterpret_cast<Fn*>(resolve_gl_import("OpenGL", name)); }

void multiply(const Matrix& m) {
    static auto* const s_multiply = gl<void(const double*)>("_glMultMatrixd");
    if (s_multiply) s_multiply(m.data());
}
Matrix times(const double* a, const double* b) {
    Matrix m{};
    for (size_t c = 0; c < 4; ++c) {
        for (size_t r = 0; r < 4; ++r) {
            for (size_t k = 0; k < 4; ++k) m[c * 4 + r] += a[k * 4 + r] * b[c * 4 + k];
        }
    }
    return m;
}
bool invert(Matrix m, Matrix& out) {  // Gauss and Jordan, with the largest number of each column
    out = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    for (size_t i = 0; i < 4; ++i) {
        size_t best = i;
        for (size_t k = i + 1; k < 4; ++k) {
            if (std::fabs(m[k * 4 + i]) > std::fabs(m[best * 4 + i])) best = k;
        }
        if (m[best * 4 + i] == 0) return false;
        for (size_t k = 0; k < 4; ++k) std::swap(m[i * 4 + k], m[best * 4 + k]), std::swap(out[i * 4 + k], out[best * 4 + k]);
        const double by = 1 / m[i * 4 + i];
        for (size_t k = 0; k < 4; ++k) m[i * 4 + k] *= by, out[i * 4 + k] *= by;
        for (size_t r = 0; r < 4; ++r) {
            const double f = r == i ? 0 : m[r * 4 + i];
            for (size_t k = 0; k < 4; ++k) m[r * 4 + k] -= f * m[i * 4 + k], out[r * 4 + k] -= f * out[i * 4 + k];
        }
    }
    return true;
}
std::array<double, 4> apply(const Matrix& m, double x, double y, double z) {
    std::array<double, 4> v{};
    for (size_t r = 0; r < 4; ++r) v[r] = m[r] * x + m[4 + r] * y + m[8 + r] * z + m[12 + r];
    return v;
}

void perspective(double angle, double aspect, double near, double far) {
    const double half = angle / 2 * kDegree;
    if (near == far || aspect == 0 || std::sin(half) == 0) return;
    const double f = std::cos(half) / std::sin(half);
    multiply({f / aspect, 0, 0, 0, 0, f, 0, 0, 0, 0, (far + near) / (near - far), -1, 0, 0, 2 * near * far / (near - far), 0});
}
void ortho_2d(double left, double right, double bottom, double top) {
    static auto* const s_ortho = gl<void(double, double, double, double, double, double)>("_glOrtho");
    if (s_ortho) s_ortho(left, right, bottom, top, -1, 1);
}
void look_at(double ex, double ey, double ez, double cx, double cy, double cz, double ux, double uy, double uz) {
    using V = std::array<double, 3>;
    const auto unit = [](V v) {
        const double n = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
        return n == 0 ? v : V{v[0] / n, v[1] / n, v[2] / n};
    };
    const auto cross = [](const V& a, const V& b) { return V{a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]}; };
    const auto from_eye = [&](const V& v) { return -(v[0] * ex + v[1] * ey + v[2] * ez); };
    const V ahead = unit({cx - ex, cy - ey, cz - ez}), side = unit(cross(ahead, {ux, uy, uz})), up = cross(side, ahead);
    multiply({side[0], up[0], -ahead[0], 0, side[1], up[1], -ahead[1], 0, side[2], up[2], -ahead[2], 0, from_eye(side), from_eye(up), -from_eye(ahead), 1});
}
void pick_matrix(double x, double y, double width, double height, const int32_t* view) {
    if (!view || width <= 0 || height <= 0) return;
    multiply({view[2] / width, 0, 0, 0, 0, view[3] / height, 0, 0, 0, 0, 1, 0, (view[2] - 2 * (x - view[0])) / width,
              (view[3] - 2 * (y - view[1])) / height, 0, 1});
}
int32_t project(double x, double y, double z, const double* model, const double* projection, const int32_t* view, double* wx, double* wy, double* wz) {
    const auto v = apply(times(projection, model), x, y, z);
    if (v[3] == 0) return 0;
    if (wx) *wx = view[0] + view[2] * (v[0] / v[3] + 1) / 2;
    if (wy) *wy = view[1] + view[3] * (v[1] / v[3] + 1) / 2;
    if (wz) *wz = (v[2] / v[3] + 1) / 2;
    return 1;
}
int32_t unproject(double x, double y, double z, const double* model, const double* projection, const int32_t* view, double* ox, double* oy, double* oz) {
    Matrix back;
    if (view[2] == 0 || view[3] == 0 || !invert(times(projection, model), back)) return 0;
    const auto v = apply(back, (x - view[0]) / view[2] * 2 - 1, (y - view[1]) / view[3] * 2 - 1, z * 2 - 1);
    if (v[3] == 0) return 0;
    if (ox) *ox = v[0] / v[3];
    if (oy) *oy = v[1] / v[3];
    if (oz) *oz = v[2] / v[3];
    return 1;
}

// The driver makes the smaller pictures, and takes sizes that are no powers of two.
int32_t mipmaps(uint32_t target, int32_t internal, int32_t width, int32_t height, uint32_t format, uint32_t type, const void* data) {
    static auto* const s_image = gl<void(uint32_t, int32_t, int32_t, int32_t, int32_t, int32_t, uint32_t, uint32_t, const void*)>("_glTexImage2D");
    static auto* const s_parameter = gl<void(uint32_t, uint32_t, int32_t)>("_glTexParameteri");
    if (width < 1 || height < 1) return kInvalidValue;
    if (!s_image || !s_parameter) return 0;
    constexpr uint32_t kGenerateMipmap = 0x8191, kCubeMap = 0x8513, kFirstFace = 0x8515;
    const uint32_t texture = target >= kFirstFace && target < kFirstFace + 6 ? kCubeMap : target;
    s_parameter(texture, kGenerateMipmap, 1);
    s_image(target, 0, internal, width, height, 0, format, type, data);
    s_parameter(texture, kGenerateMipmap, 0);
    return 0;
}

const char* error_string(uint32_t e) {
    switch (e) {
    case 0: return "no error";
    case 0x0500: case 100900: return "invalid enumerant";
    case 0x0501: case 100901: return "invalid value";
    case 0x0502: case 100904: return "invalid operation";
    case 0x0503: return "stack overflow";
    case 0x0504: return "stack underflow";
    case 0x0505: case 100902: return "out of memory";
    case 0x0506: return "invalid framebuffer operation";
    default: return nullptr;
    }
}
const char* get_string(uint32_t name) { return name == 100800 ? "1.3 MacOSX" : name == 100801 ? "" : nullptr; }
uint8_t check_extension(const char* name, const char* all) {
    const std::string_view wanted = name ? name : "";
    for (std::string_view rest = all ? all : ""; !wanted.empty() && !rest.empty();) {
        const size_t end = std::min(rest.find(' '), rest.size());
        if (rest.substr(0, end) == wanted) return 1;
        rest.remove_prefix(std::min(end + 1, rest.size()));
    }
    return 0;
}

void register_all(loader::SymbolResolver& resolver) {
    const auto reg = [&](const char* name, auto fn) {
        resolver.register_host_library_symbol("OpenGL", name, ::machlator::x86::host_fn(+fn));
    };
    reg("_gluPerspective", &perspective);
    reg("_gluOrtho2D", &ortho_2d);
    reg("_gluLookAt", &look_at);
    reg("_gluPickMatrix", &pick_matrix);
    reg("_gluProject", &project);
    reg("_gluUnProject", &unproject);
    reg("_gluBuild2DMipmaps", &mipmaps);
    reg("_gluErrorString", &error_string);
    reg("_gluGetString", &get_string);
    reg("_gluCheckExtension", &check_extension);
}

}  // namespace glu
