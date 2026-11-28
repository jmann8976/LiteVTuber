// LiteVTuber — Ultra-Low-RAM Native Windows VTuber Avatar Renderer
// - Native Win32 + OpenGL 2.5D Mesh & Spring Physics Renderer (~20-40 MB RAM)
// - Windows WASAPI Audio Engine: Live System Audio Loopback (for testing on Twitch streams!) + Mic
// - Built-in HTTP + WebSocket Server (port 8765) for zero-install Android USB Face Tracking
//
// Hotkeys:
//   M        - Toggle Audio Source: STREAM (Desktop Loopback) vs MICROPHONE
//   V        - Toggle Voice-Focus Filter (300-3400 Hz bandpass; ignores game bass)
//   B        - Cycle Background: Dark Preview -> Transparent (OBS) -> Chroma Green
//   H        - Toggle HUD overlay (hide before capturing in OBS)
//   1..5     - Expressions: 1 Normal, 2 Happy/Blush, 3 Hyped, 4 Cozy, 5 Chaos Demon
//   Up/Down  - Adjust Audio Sensitivity Gain
//   Space    - Trigger manual cute bounce / blink test
//   R        - Reload assets/rig.cfg & assets/avatar.png live

#define _WINSOCK_DEPRECATED_NO_WARNINGS
#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <objidl.h>
#include <dwmapi.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <functiondiscoverykeys_devpkey.h>
#include <psapi.h>
#include <bcrypt.h>
#include <mmsystem.h>
#include <shellapi.h>
#include <winhttp.h>
#include <gl/GL.h>

#include <algorithm>
using std::min;
using std::max;
#include <gdiplus.h>

#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <malloc.h>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

// Standard OpenGL 1.4 constant for premultiplied/separate alpha blending
#ifndef GL_CLAMP_TO_EDGE
#define GL_CLAMP_TO_EDGE 0x812F
#endif

// ============================================================================
// Configuration & Shared State
// ============================================================================

struct RigConfig {
    std::string avatarPath = "assets/avatar.png";
    float headPivotX = 0.665f, headPivotY = 0.546f;
    float headCenterX = 0.590f, headCenterY = 0.390f;
    float headRadiusX = 0.290f, headRadiusY = 0.260f;
    float faceAngleDeg = -28.8f;

    float eyeLX = 0.543f, eyeLY = 0.425f, eyeLW = 0.084f, eyeLH = 0.032f;
    float eyeRX = 0.655f, eyeRY = 0.367f, eyeRW = 0.088f, eyeRH = 0.035f;

    float mouthX = 0.629f, mouthY = 0.451f, mouthW = 0.068f, mouthH = 0.042f;
    float cheekLX = 0.558f, cheekLY = 0.465f;
    float cheekRX = 0.689f, cheekRY = 0.402f;
    float breathX = 0.635f, breathY = 0.760f;

    float skinR = 234.0f / 255.0f, skinG = 95.0f / 255.0f, skinB = 66.0f / 255.0f;
    float lashR = 36.0f / 255.0f, lashG = 6.0f / 255.0f, lashB = 4.0f / 255.0f;

    float audioGain = 2.8f;
    float noiseFloor = 0.015f;

    // Live head placement & motion tuning (editable from http://localhost:8765/config)
    float headOffX = 0.0f;
    float headOffY = 0.0f;
    float headScale = 1.0f;
    float headRotDeg = 15.0f;
    float blushScale = 1.0f;
    float headMotion = 1.0f;
    float headYaw = 1.0f;
    float bodyBounce = 1.0f;
    bool linkHeadBody = true;
    float tentacleSpeed = 1.0f;
    float tentacleScale = 1.0f;
    float tentacleOffX = 0.0f;
    float tentacleOffY = 0.0f;
    float tentacleSpread = 0.0f;
    std::string tentacleColor = "green";
    float tentX[5]     = {0.0f, 0.0f, 0.0f, 0.0f, 0.0f};
    float tentY[5]     = {0.0f, 0.0f, 0.0f, 0.0f, 0.0f};
    float tentAng[5]   = {0.0f, 0.0f, 0.0f, 0.0f, 0.0f};
    float tentScale[5] = {1.0f, 1.0f, 1.0f, 1.0f, 1.0f};
    float blinkThresh = 0.58f;
    float winkSens = 0.65f;
    float smileThresh = 0.30f;
    std::string seat = "velvet_bench";
    float seatOffX = 0.0f;
    float seatOffY = 0.0f;
    float seatScale = 1.0f;
    std::string layerOrder = "back_hair,neck_filler,body,head,props_overlay,blush,eyes,mouth,eyebrows,glasses,bangs";
};

static std::vector<std::string> parseLayerOrder(const std::string& raw) {
    static const char* kDefaults[] = {
        "back_hair", "neck_filler", "body", "head", "props_overlay",
        "blush", "eyes", "mouth", "eyebrows", "glasses", "bangs"
    };
    std::vector<std::string> out;
    auto isValid = [&](const std::string& tok) {
        for (const char* d : kDefaults) if (tok == d) return true;
        return false;
    };
    size_t pos = 0;
    while (pos < raw.size()) {
        size_t comma = raw.find(',', pos);
        std::string tok = (comma == std::string::npos) ? raw.substr(pos) : raw.substr(pos, comma - pos);
        size_t a = tok.find_first_not_of(" \t\r\n");
        size_t b = tok.find_last_not_of(" \t\r\n");
        tok = (a == std::string::npos) ? "" : tok.substr(a, b - a + 1);
        if (isValid(tok) && std::find(out.begin(), out.end(), tok) == out.end()) {
            out.push_back(tok);
        }
        if (comma == std::string::npos) break;
        pos = comma + 1;
    }
    for (const char* d : kDefaults) {
        if (std::find(out.begin(), out.end(), std::string(d)) == out.end()) out.push_back(d);
    }
    return out;
}

static std::string normalizeLayerOrder(const std::string& raw) {
    auto list = parseLayerOrder(raw);
    std::string out;
    for (size_t i = 0; i < list.size(); ++i) {
        if (i > 0) out += ",";
        out += list[i];
    }
    return out;
}

struct AudioState {
    float level = 0.0f;       // Smoothed speech envelope 0..1
    float rawPeak = 0.0f;     // Raw pre-threshold peak 0..1
    float vowelWidth = 0.5f;  // 0 = rounded O/U, 0.5 = central A, 1 = bright/stretched Ee
    float fricative = 0.0f;   // 0..1 high-freq airflow/consonant energy (F/V/S/Th)
    float burst = 0.0f;       // Speech onset impulse 0..1
    bool active = false;
    bool loopback = true;
    bool voiceFilter = true;
    std::string deviceName = "Initializing...";
};

struct TrackerState {
    bool connected = false;
    float yaw = 0.0f;         // -1..1
    float pitch = 0.0f;       // -1..1
    float roll = 0.0f;        // -1..1
    float blinkL = 0.0f;      // 0..1
    float blinkR = 0.0f;      // 0..1
    float gazeX = 0.0f;       // -1..1
    float gazeY = 0.0f;       // -1..1
    float brow = 0.0f;        // 0..1
    float jaw = 0.0f;         // 0..1
    float smile = 0.0f;       // 0..1
    double lastPacketTime = 0.0;
    float trackerFps = 0.0f;
};

struct Particle {
    float x, y, vx, vy, life, maxLife, size;
    int kind; // 0 = heart, 1 = sparkle, 2 = zzz
};

static std::atomic<bool> g_running{true};
static std::atomic<bool> g_wantLoopback{true};
static std::atomic<bool> g_voiceFilter{true};
static std::atomic<bool> g_audioReset{false};
static std::atomic<float> g_audioGain{2.8f};
static std::atomic<float> g_noiseFloor{0.015f};

static std::mutex g_audioMtx;
static AudioState g_audio;

static std::mutex g_trackMtx;
static TrackerState g_track;

static constexpr const char* APP_VERSION = "1.2.19";

struct UpdateState {
    std::string repo = "jmann8976/LiteVTuber"; // Default GitHub repo (overridable in assets/app.cfg)
    std::string status = "idle";      // idle | checking | up_to_date | available | downloading | installing | error | unconfigured
    std::string latestVersion = "";
    std::string downloadUrl = "";
    std::string releaseUrl = "";
    std::string notes = "";
    std::string message = "";
    int progressPct = 0;
};

static std::mutex g_updMtx;
static UpdateState g_upd;
static HWND g_mainHwnd = nullptr;

static std::string sanitizeRepo(const std::string& raw) {
    std::string s = raw;
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r' || s.front() == '\n')) s.erase(s.begin());
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n' || s.back() == '/')) s.pop_back();
    // Accept full GitHub URLs like https://github.com/owner/repo(.git)
    size_t gh = s.find("github.com/");
    if (gh != std::string::npos) s = s.substr(gh + 11);
    if (s.size() > 4 && s.substr(s.size() - 4) == ".git") s.resize(s.size() - 4);
    std::string clean;
    for (char c : s) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.' || c == '/')
            clean.push_back(c);
    }
    size_t sl = clean.find('/');
    if (sl == std::string::npos || sl == 0 || sl + 1 >= clean.size()) return "";
    if (clean.find('/', sl + 1) != std::string::npos) clean = clean.substr(0, clean.find('/', sl + 1));
    if (clean.find("..") != std::string::npos) return "";
    return clean;
}

static std::mutex g_rigMtx;
static RigConfig g_rig;
static std::string g_activeAvatar = "creatures-digital-parts";
static std::string g_exeDir;

static std::atomic<int> g_bgMode{0};        // 0 = Dark Preview, 1 = Transparent OBS, 2 = Chroma Green
static std::atomic<bool> g_bgDirty{false};
static std::atomic<bool> g_showHud{true};
static std::atomic<bool> g_showTentacles{true};
static std::atomic<int> g_mood{1};          // 1=Normal, 2=Happy/Blush, 3=Hyped, 4=Cozy, 5=Chaos
static std::atomic<bool> g_freezeMotion{false};
static std::atomic<int> g_testEye{-1};      // -1=Auto, 0=Open, 1=Happy, 2=Smug, 3=Closed, 4=Wink
static std::atomic<int> g_testMouth{-1};    // -1=Auto, 0..10 specific mouth sprite
static std::atomic<bool> g_needReload{false};
static std::atomic<bool> g_needSeatReload{false};
static std::atomic<bool> g_needTentacleReload{false};
static std::atomic<bool> g_needRecenter{false};
static std::atomic<int>  g_fxHighlightSlot{-1};
static std::atomic<double> g_fxHighlightUntil{0.0};

struct FxSlotMeta {
    bool active = false;
    int texIdx = -1;
    bool flipX = false;
    std::string relPath;
    std::string name;
};
static FxSlotMeta g_fxSlots[5];

struct FxHighlightBox {
    bool valid = false;
    int slot = -1;
    float px = 0.0f, py = 0.0f;
    float x0 = 0.0f, y0 = 0.0f, x1 = 0.0f, y1 = 0.0f;
    float x2 = 0.0f, y2 = 0.0f, x3 = 0.0f, y3 = 0.0f;
};
static FxHighlightBox g_lastFxHighlight;

static void drawText(float x, float y, const char* txt, float r, float g, float b, float a = 1.0f);
static void drawRect(float x, float y, float w, float h, float r, float g, float b, float a);
static std::atomic<bool> g_alwaysOnTop{false};
static std::atomic<bool> g_topmostDirty{false};
static std::atomic<bool> g_keepAliveMinimize{true};
static std::atomic<int> g_winW{800};
static std::atomic<int> g_winH{760};
static float g_manualPulse = 0.0f;

static std::string resolvePath(const std::string& rel);

static std::string sanitizeSeatName(const std::string& raw) {
    std::string s = raw;
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r' || s.front() == '\n')) s.erase(s.begin());
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n')) s.pop_back();
    if (s.empty() || s == "none" || s.find("..") != std::string::npos) return "none";
    for (char c : s) {
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                  (c >= '0' && c <= '9') || c == '_' || c == '-' || c == ' ' || c == '.';
        if (!ok) return "none";
    }
    return s;
}

static std::vector<std::string> listAvailableSeats() {
    std::vector<std::string> seats;
    seats.push_back("none");
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::path dir(resolvePath("assets/seats"));
    if (fs::exists(dir, ec) && fs::is_directory(dir, ec)) {
        std::vector<std::string> found;
        for (const auto& entry : fs::directory_iterator(dir, ec)) {
            if (entry.is_directory(ec)) {
                if (fs::exists(entry.path() / "bg.png", ec) || fs::exists(entry.path() / "chair_bg.png", ec)) {
                    std::string name = sanitizeSeatName(entry.path().filename().string());
                    if (name != "none") found.push_back(name);
                }
            } else if (entry.is_regular_file(ec)) {
                std::string ext = entry.path().extension().string();
                std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c){ return (char)std::tolower(c); });
                if (ext == ".png") {
                    std::string name = sanitizeSeatName(entry.path().stem().string());
                    if (name != "none") found.push_back(name);
                }
            }
        }
        std::sort(found.begin(), found.end());
        found.erase(std::unique(found.begin(), found.end()), found.end());
        for (const auto& f : found) seats.push_back(f);
    }
    if (seats.size() == 1 && fs::exists(resolvePath("assets/sprites/chair_bg.png"), ec)) {
        seats.push_back("default");
    }
    return seats;
}

static std::vector<std::string> listFxPacksInDir(const std::string& relDir, bool allowLoosePng) {
    std::vector<std::string> packs;
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::path dir(resolvePath(relDir));
    if (!fs::exists(dir, ec) || !fs::is_directory(dir, ec)) return packs;
    for (const auto& entry : fs::directory_iterator(dir, ec)) {
        if (entry.is_directory(ec)) {
            bool hasPng = false;
            for (const auto& f : fs::directory_iterator(entry.path(), ec)) {
                if (!f.is_regular_file(ec)) continue;
                std::string ext = f.path().extension().string();
                std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c){ return (char)std::tolower(c); });
                if (ext == ".png") { hasPng = true; break; }
            }
            if (hasPng) {
                std::string name = sanitizeSeatName(entry.path().filename().string());
                if (name != "none") packs.push_back(name);
            }
        } else if (allowLoosePng && entry.is_regular_file(ec)) {
            std::string ext = entry.path().extension().string();
            std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c){ return (char)std::tolower(c); });
            if (ext == ".png") {
                std::string name = sanitizeSeatName(entry.path().stem().string());
                if (name != "none") packs.push_back(name);
            }
        }
    }
    std::sort(packs.begin(), packs.end());
    packs.erase(std::unique(packs.begin(), packs.end()), packs.end());
    return packs;
}

static std::vector<std::string> listAvailableTentacleColors() {
    auto customPacks  = listFxPacksInDir("assets/fx", true);
    auto builtinPacks = listFxPacksInDir("assets/tentacles", false);
    std::vector<std::string> packs = customPacks;
    for (const auto& b : builtinPacks) {
        if (std::find(packs.begin(), packs.end(), b) == packs.end()) packs.push_back(b);
    }
    namespace fs = std::filesystem;
    std::error_code ec;
    if (packs.empty() && fs::exists(resolvePath("assets/sprites/tentacle_0.png"), ec)) {
        packs.push_back("green");
    }
    return packs;
}

struct AvatarPackInfo {
    std::string id;
    bool modular = false;
    bool hasThumb = false;
    bool isLoosePng = false;
};

static std::string sanitizeAvatarId(const std::string& raw) {
    std::string out;
    for (char c : raw) {
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-') out.push_back(c);
        else if (c >= 'A' && c <= 'Z') out.push_back((char)(c - 'A' + 'a'));
        else if (c == ' ' || c == '.') out.push_back('_');
    }
    while (!out.empty() && (out.front() == '_' || out.front() == '-')) out.erase(out.begin());
    while (!out.empty() && (out.back() == '_' || out.back() == '-')) out.pop_back();
    if (out.empty() || out == "none" || out.find("..") != std::string::npos) return "";
    if (out.size() > 48) out.resize(48);
    return out;
}

static std::vector<AvatarPackInfo> listAvailableAvatars() {
    std::vector<AvatarPackInfo> list;
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::path dir(resolvePath("assets/avatars"));
    if (fs::exists(dir, ec) && fs::is_directory(dir, ec)) {
        for (const auto& entry : fs::directory_iterator(dir, ec)) {
            if (entry.is_directory(ec)) {
                std::string id = sanitizeAvatarId(entry.path().filename().string());
                if (id.empty()) continue;
                bool hasAv = fs::exists(entry.path() / "avatar.png", ec);
                bool hasMod = fs::exists(entry.path() / "sprites" / "body_layer.png", ec) &&
                              fs::exists(entry.path() / "sprites" / "head_layer.png", ec);
                if (hasAv || hasMod) {
                    list.push_back({id, hasMod, hasAv || fs::exists(entry.path() / "sprites" / "head_layer.png", ec), false});
                }
            } else if (entry.is_regular_file(ec)) {
                std::string ext = entry.path().extension().string();
                std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c){ return (char)std::tolower(c); });
                if (ext == ".png") {
                    std::string id = sanitizeAvatarId(entry.path().stem().string());
                    if (!id.empty()) list.push_back({id, false, true, true});
                }
            }
        }
        std::sort(list.begin(), list.end(), [](const AvatarPackInfo& a, const AvatarPackInfo& b){ return a.id < b.id; });
    }
    if (list.empty() && fs::exists(resolvePath("assets/avatar.png"), ec)) {
        bool hasMod = fs::exists(resolvePath("assets/sprites/body_layer.png"), ec);
        list.push_back({"default", hasMod, true, false});
    }
    return list;
}

static std::string getAvatarDirRel(const std::string& id) {
    namespace fs = std::filesystem;
    std::error_code ec;
    std::string packRel = "assets/avatars/" + id;
    if (fs::exists(resolvePath(packRel), ec) && fs::is_directory(resolvePath(packRel), ec)) return packRel;
    return "assets";
}

static std::string getAvatarThumbPath(const std::string& id) {
    namespace fs = std::filesystem;
    std::error_code ec;
    std::string p1 = resolvePath("assets/avatars/" + id + "/avatar.png");
    if (fs::exists(p1, ec)) return p1;
    std::string p2 = resolvePath("assets/avatars/" + id + ".png");
    if (fs::exists(p2, ec)) return p2;
    std::string p3 = resolvePath("assets/avatars/" + id + "/sprites/head_layer.png");
    if (fs::exists(p3, ec)) return p3;
    return resolvePath("assets/avatar.png");
}

static void loadAppConfig() {
    std::ifstream in(resolvePath("assets/app.cfg"));
    if (in.good()) {
        std::string line;
        while (std::getline(in, line)) {
            size_t hash = line.find('#');
            if (hash != std::string::npos) line = line.substr(0, hash);
            size_t eq = line.find('=');
            if (eq == std::string::npos) continue;
            auto trim = [](std::string s) {
                size_t a = s.find_first_not_of(" \t\r\n");
                size_t b = s.find_last_not_of(" \t\r\n");
                return (a == std::string::npos) ? "" : s.substr(a, b - a + 1);
            };
            std::string k = trim(line.substr(0, eq));
            std::string v = trim(line.substr(eq + 1));
            if (k == "active_avatar") {
                std::string clean = sanitizeAvatarId(v);
                if (!clean.empty()) {
                    std::lock_guard<std::mutex> lk(g_rigMtx);
                    g_activeAvatar = clean;
                }
            } else if (k == "update_repo") {
                std::string clean = sanitizeRepo(v);
                std::lock_guard<std::mutex> lk(g_updMtx);
                if (v.empty()) g_upd.repo.clear();
                else if (!clean.empty()) g_upd.repo = clean;
            } else if (k == "keep_alive_minimize") {
                g_keepAliveMinimize.store(v != "0" && v != "false");
            }
        }
    }
    auto avs = listAvailableAvatars();
    std::lock_guard<std::mutex> lk(g_rigMtx);
    bool found = false;
    for (const auto& a : avs) if (a.id == g_activeAvatar) { found = true; break; }
    if (!found && !avs.empty()) g_activeAvatar = avs[0].id;
}

static bool saveAppConfig() {
    std::string curAv, curRepo;
    { std::lock_guard<std::mutex> lk(g_rigMtx); curAv = g_activeAvatar; }
    { std::lock_guard<std::mutex> lk(g_updMtx); curRepo = g_upd.repo; }
    std::ofstream out(resolvePath("assets/app.cfg"), std::ios::trunc);
    if (!out.good()) return false;
    out << "# LiteVTuber Global App Configuration\n"
        << "active_avatar=" << curAv << "\n"
        << "update_repo=" << curRepo << "\n"
        << "keep_alive_minimize=" << (g_keepAliveMinimize.load() ? 1 : 0) << "\n";
    return true;
}

static void saveBackbufferBMP(const char* path, int w, int h) {
    std::vector<uint8_t> px((size_t)w * h * 3);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, w, h, GL_BGR_EXT, GL_UNSIGNED_BYTE, px.data());
    int rowStride = (w * 3 + 3) & ~3;
    int imgSize = rowStride * h;
    BITMAPFILEHEADER bfh = {};
    bfh.bfType = 0x4D42;
    bfh.bfOffBits = sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER);
    bfh.bfSize = bfh.bfOffBits + imgSize;
    BITMAPINFOHEADER bih = {};
    bih.biSize = sizeof(BITMAPINFOHEADER);
    bih.biWidth = w;
    bih.biHeight = h;
    bih.biPlanes = 1;
    bih.biBitCount = 24;
    bih.biSizeImage = imgSize;
    std::ofstream f(path, std::ios::binary);
    if (!f.good()) return;
    f.write((const char*)&bfh, sizeof(bfh));
    f.write((const char*)&bih, sizeof(bih));
    std::vector<uint8_t> pad(rowStride - w * 3, 0);
    for (int y = 0; y < h; ++y) {
        f.write((const char*)&px[(size_t)y * w * 3], w * 3);
        if (!pad.empty()) f.write((const char*)pad.data(), pad.size());
    }
}

static double nowSeconds() {
    static LARGE_INTEGER freq = []() {
        LARGE_INTEGER f; QueryPerformanceFrequency(&f); return f;
    }();
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart / (double)freq.QuadPart;
}

static float clampf(float v, float lo, float hi) {
    return (v < lo) ? lo : ((v > hi) ? hi : v);
}

static float smoothstep(float e0, float e1, float x) {
    float t = clampf((x - e0) / (e1 - e0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

static std::string getExeDir() {
    char buf[MAX_PATH] = {};
    GetModuleFileNameA(nullptr, buf, MAX_PATH);
    std::string p(buf);
    size_t pos = p.find_last_of("\\/");
    return (pos != std::string::npos) ? p.substr(0, pos + 1) : "";
}

static std::string resolvePath(const std::string& rel) {
    if (rel.size() > 2 && (rel[1] == ':' || rel[0] == '\\' || rel[0] == '/')) return rel;
    namespace fs = std::filesystem;
    std::error_code ec;
    // Support both dev layout (assets/, web/, adb.exe) and clean packaged layout (data/assets/, data/web/, data/bin/)
    std::string p1 = g_exeDir + rel;
    if (fs::exists(fs::path(p1), ec)) return p1;
    std::string p2 = g_exeDir + "data\\" + rel;
    if (fs::exists(fs::path(p2), ec)) return p2;
    std::string p3 = g_exeDir + "data\\bin\\" + rel;
    if (fs::exists(fs::path(p3), ec)) return p3;
    // If creating a new file in packaged layout (where data/ folder exists), default inside data/
    if (fs::exists(fs::path(g_exeDir + "data\\assets"), ec)) return p2;
    return p1;
}

static std::string getActiveRigCfgRel() {
    std::string curAv;
    { std::lock_guard<std::mutex> lk(g_rigMtx); curAv = g_activeAvatar; }
    namespace fs = std::filesystem;
    std::error_code ec;
    std::string dirRel = "assets/avatars/" + curAv;
    if (fs::exists(resolvePath(dirRel), ec) && fs::is_directory(resolvePath(dirRel), ec)) {
        return dirRel + "/rig.cfg";
    }
    return "assets/rig.cfg";
}

static void loadRigConfig(const std::string& path) {
    // Reset rig to clean defaults before reading the active avatar's rig.cfg
    {
        std::lock_guard<std::mutex> lk(g_rigMtx);
        RigConfig fresh;
        fresh.headRotDeg = 0.0f;
        fresh.faceAngleDeg = 0.0f;
        fresh.bodyBounce = 0.0f;
        fresh.seat = "none";
        fresh.tentacleColor = "green";
        namespace fs = std::filesystem;
        std::error_code ec;
        std::string avPackImg = "assets/avatars/" + g_activeAvatar + "/avatar.png";
        std::string avLooseImg = "assets/avatars/" + g_activeAvatar + ".png";
        if (fs::exists(resolvePath(avPackImg), ec)) fresh.avatarPath = avPackImg;
        else if (fs::exists(resolvePath(avLooseImg), ec)) fresh.avatarPath = avLooseImg;
        else fresh.avatarPath = "assets/avatar.png";
        g_rig = fresh;
    }

    std::ifstream in(resolvePath(path));
    if (!in.good()) return;
    bool hasShowTentaclesKey = false;
    std::lock_guard<std::mutex> lk(g_rigMtx);
    std::string line;
    while (std::getline(in, line)) {
        size_t hash = line.find('#');
        if (hash != std::string::npos) line = line.substr(0, hash);
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        auto trim = [](std::string s) {
            size_t a = s.find_first_not_of(" \t\r\n");
            size_t b = s.find_last_not_of(" \t\r\n");
            return (a == std::string::npos) ? "" : s.substr(a, b - a + 1);
        };
        std::string k = trim(line.substr(0, eq));
        std::string v = trim(line.substr(eq + 1));
        if (k.empty() || v.empty()) continue;
        auto fv = [&]() { return std::strtof(v.c_str(), nullptr); };
        if (k == "avatar_path") {
            // Resolve relative avatar_path inside active avatar pack if present
            namespace fs = std::filesystem;
            std::error_code ec;
            std::string packAv = "assets/avatars/" + g_activeAvatar + "/avatar.png";
            if (fs::exists(resolvePath(packAv), ec)) g_rig.avatarPath = packAv;
            else g_rig.avatarPath = v;
        }
        else if (k == "head_pivot_x") g_rig.headPivotX = fv();
        else if (k == "head_pivot_y") g_rig.headPivotY = fv();
        else if (k == "head_center_x") g_rig.headCenterX = fv();
        else if (k == "head_center_y") g_rig.headCenterY = fv();
        else if (k == "head_radius_x") g_rig.headRadiusX = fv();
        else if (k == "head_radius_y") g_rig.headRadiusY = fv();
        else if (k == "head_off_x") g_rig.headOffX = fv();
        else if (k == "head_off_y") g_rig.headOffY = fv();
        else if (k == "head_scale") g_rig.headScale = fv();
        else if (k == "head_rot_deg") g_rig.headRotDeg = fv();
        else if (k == "face_angle_deg") g_rig.faceAngleDeg = fv();
        else if (k == "eye_l_x") g_rig.eyeLX = fv();
        else if (k == "eye_l_y") g_rig.eyeLY = fv();
        else if (k == "eye_l_w") g_rig.eyeLW = fv();
        else if (k == "eye_l_h") g_rig.eyeLH = fv();
        else if (k == "eye_r_x") g_rig.eyeRX = fv();
        else if (k == "eye_r_y") g_rig.eyeRY = fv();
        else if (k == "eye_r_w") g_rig.eyeRW = fv();
        else if (k == "eye_r_h") g_rig.eyeRH = fv();
        else if (k == "mouth_x") g_rig.mouthX = fv();
        else if (k == "mouth_y") g_rig.mouthY = fv();
        else if (k == "mouth_w") g_rig.mouthW = fv();
        else if (k == "mouth_h") g_rig.mouthH = fv();
        else if (k == "cheek_l_x") g_rig.cheekLX = fv();
        else if (k == "cheek_l_y") g_rig.cheekLY = fv();
        else if (k == "cheek_r_x") g_rig.cheekRX = fv();
        else if (k == "cheek_r_y") g_rig.cheekRY = fv();
        else if (k == "blush_scale") g_rig.blushScale = fv();
        else if (k == "breath_x") g_rig.breathX = fv();
        else if (k == "breath_y") g_rig.breathY = fv();
        else if (k == "skin_r") g_rig.skinR = fv() / 255.0f;
        else if (k == "skin_g") g_rig.skinG = fv() / 255.0f;
        else if (k == "skin_b") g_rig.skinB = fv() / 255.0f;
        else if (k == "lash_r") g_rig.lashR = fv() / 255.0f;
        else if (k == "lash_g") g_rig.lashG = fv() / 255.0f;
        else if (k == "lash_b") g_rig.lashB = fv() / 255.0f;
        else if (k == "audio_gain") { g_rig.audioGain = fv(); g_audioGain.store(g_rig.audioGain); }
        else if (k == "noise_floor") { g_rig.noiseFloor = fv(); g_noiseFloor.store(g_rig.noiseFloor); }
        else if (k == "head_motion") g_rig.headMotion = fv();
        else if (k == "head_yaw") g_rig.headYaw = clampf(fv(), 0.0f, 2.0f);
        else if (k == "body_bounce") g_rig.bodyBounce = fv();
        else if (k == "link_head_body") g_rig.linkHeadBody = (fv() >= 0.5f);
        else if (k == "tentacle_speed") g_rig.tentacleSpeed = fv();
        else if (k == "tentacle_scale") g_rig.tentacleScale = fv();
        else if (k == "tentacle_off_x") g_rig.tentacleOffX = fv();
        else if (k == "tentacle_off_y") g_rig.tentacleOffY = fv();
        else if (k == "tentacle_spread") g_rig.tentacleSpread = fv();
        else if (k == "tentacle_color") {
            std::string c = sanitizeSeatName(v);
            g_rig.tentacleColor = (c == "none") ? "green" : c;
        }
        else if (k == "blink_thresh") g_rig.blinkThresh = clampf(fv(), 0.25f, 0.90f);
        else if (k == "wink_sens") g_rig.winkSens = clampf(fv(), 0.0f, 1.0f);
        else if (k == "smile_thresh") g_rig.smileThresh = clampf(fv(), 0.10f, 0.85f);
        else if (k == "audio_mode") {
            bool wantLb = (v != "mic" && v != "0" && v != "false");
            if (wantLb != g_wantLoopback.load()) { g_wantLoopback.store(wantLb); g_audioReset.store(true); }
        }
        else if (k == "voice_filter") g_voiceFilter.store(fv() >= 0.5f);
        else if (k == "bg_mode") {
            int bm = (int)clampf(fv(), 0.0f, 2.0f);
            if (bm != g_bgMode.load()) { g_bgMode.store(bm); g_bgDirty.store(true); }
        }
        else if (k == "show_hud") g_showHud.store(fv() >= 0.5f);
        else if (k == "show_tentacles") { g_showTentacles.store(fv() >= 0.5f); hasShowTentaclesKey = true; }
        else if (k == "always_on_top") { g_alwaysOnTop.store(fv() >= 0.5f); g_topmostDirty.store(true); }
        else if (k == "mood") g_mood.store((int)clampf(fv(), 1.0f, 5.0f));
        else if (k == "win_w") g_winW.store((int)clampf(fv(), 360.0f, 3840.0f));
        else if (k == "win_h") g_winH.store((int)clampf(fv(), 360.0f, 2160.0f));
        else if (k == "seat") g_rig.seat = sanitizeSeatName(v);
        else if (k == "seat_off_x") g_rig.seatOffX = clampf(fv(), -1.50f, 1.50f);
        else if (k == "seat_off_y") g_rig.seatOffY = clampf(fv(), -1.50f, 1.50f);
        else if (k == "seat_scale") g_rig.seatScale = clampf(fv(), 0.20f, 3.00f);
        else if (k == "layer_order") g_rig.layerOrder = normalizeLayerOrder(v);
        else if (k.size() >= 4 && k[0] == 't' && k[1] >= '0' && k[1] <= '4' && k[2] == '_') {
            int idx = k[1] - '0';
            std::string sub = k.substr(3);
            if (sub == "x") g_rig.tentX[idx] = clampf(fv(), -2.50f, 2.50f);
            else if (sub == "y") g_rig.tentY[idx] = clampf(fv(), -2.50f, 2.50f);
            else if (sub == "ang") g_rig.tentAng[idx] = clampf(fv(), -180.0f, 180.0f);
            else if (sub == "scale") g_rig.tentScale[idx] = clampf(fv(), 0.0f, 5.0f);
        }
    }
    if (!hasShowTentaclesKey) {
        g_showTentacles.store(g_rig.tentacleScale > 0.05f);
    }
}

static void toggleTentaclesSmart() {
    bool next = !g_showTentacles.load();
    if (next) {
        std::lock_guard<std::mutex> lk(g_rigMtx);
        if (g_rig.tentacleScale <= 0.05f) g_rig.tentacleScale = 0.82f;
    }
    g_showTentacles.store(next);
}

static bool saveRigConfig(const std::string& path) {
    saveAppConfig();
    RigConfig r;
    {
        std::lock_guard<std::mutex> lk(g_rigMtx);
        r = g_rig;
    }
    r.audioGain = g_audioGain.load();
    r.noiseFloor = g_noiseFloor.load();

    std::ofstream out(resolvePath(path), std::ios::trunc);
    if (!out.good()) return false;
    out << "# LiteVTuber Rig Configuration (saved from http://localhost:8765/config)\n\n"
        << "avatar_path=" << r.avatarPath << "\n\n"
        << "# Head placement, scale, tilt & neck pivot\n"
        << "head_off_x=" << r.headOffX << "\n"
        << "head_off_y=" << r.headOffY << "\n"
        << "head_scale=" << r.headScale << "\n"
        << "head_rot_deg=" << r.headRotDeg << "\n"
        << "head_pivot_x=" << r.headPivotX << "\n"
        << "head_pivot_y=" << r.headPivotY << "\n"
        << "head_center_x=" << r.headCenterX << "\n"
        << "head_center_y=" << r.headCenterY << "\n"
        << "head_radius_x=" << r.headRadiusX << "\n"
        << "head_radius_y=" << r.headRadiusY << "\n\n"
        << "face_angle_deg=" << r.faceAngleDeg << "\n\n"
        << "# Eyes\n"
        << "eye_l_x=" << r.eyeLX << "\n"
        << "eye_l_y=" << r.eyeLY << "\n"
        << "eye_l_w=" << r.eyeLW << "\n"
        << "eye_l_h=" << r.eyeLH << "\n"
        << "eye_r_x=" << r.eyeRX << "\n"
        << "eye_r_y=" << r.eyeRY << "\n"
        << "eye_r_w=" << r.eyeRW << "\n"
        << "eye_r_h=" << r.eyeRH << "\n\n"
        << "# Mouth & Blush\n"
        << "mouth_x=" << r.mouthX << "\n"
        << "mouth_y=" << r.mouthY << "\n"
        << "mouth_w=" << r.mouthW << "\n"
        << "mouth_h=" << r.mouthH << "\n"
        << "cheek_l_x=" << r.cheekLX << "\n"
        << "cheek_l_y=" << r.cheekLY << "\n"
        << "cheek_r_x=" << r.cheekRX << "\n"
        << "cheek_r_y=" << r.cheekRY << "\n"
        << "blush_scale=" << r.blushScale << "\n\n"
        << "# Audio, Motion & Tentacles\n"
        << "audio_gain=" << r.audioGain << "\n"
        << "noise_floor=" << r.noiseFloor << "\n"
        << "head_motion=" << r.headMotion << "\n"
        << "head_yaw=" << r.headYaw << "\n"
        << "body_bounce=" << r.bodyBounce << "\n"
        << "link_head_body=" << (r.linkHeadBody ? 1 : 0) << "\n"
        << "tentacle_speed=" << r.tentacleSpeed << "\n"
        << "tentacle_scale=" << r.tentacleScale << "\n"
        << "tentacle_off_x=" << r.tentacleOffX << "\n"
        << "tentacle_off_y=" << r.tentacleOffY << "\n"
        << "tentacle_spread=" << r.tentacleSpread << "\n"
        << "tentacle_color=" << r.tentacleColor << "\n"
        << "blink_thresh=" << r.blinkThresh << "\n"
        << "wink_sens=" << r.winkSens << "\n"
        << "smile_thresh=" << r.smileThresh << "\n\n"
        << "# Startup Preferences\n"
        << "audio_mode=" << (g_wantLoopback.load() ? "stream" : "mic") << "\n"
        << "voice_filter=" << (g_voiceFilter.load() ? 1 : 0) << "\n"
        << "bg_mode=" << g_bgMode.load() << "\n"
        << "show_hud=" << (g_showHud.load() ? 1 : 0) << "\n"
        << "show_tentacles=" << (g_showTentacles.load() ? 1 : 0) << "\n"
        << "always_on_top=" << (g_alwaysOnTop.load() ? 1 : 0) << "\n"
        << "mood=" << g_mood.load() << "\n"
        << "win_w=" << g_winW.load() << "\n"
        << "win_h=" << g_winH.load() << "\n\n"
        << "# Seat\n"
        << "seat=" << r.seat << "\n"
        << "seat_off_x=" << r.seatOffX << "\n"
        << "seat_off_y=" << r.seatOffY << "\n"
        << "seat_scale=" << r.seatScale << "\n"
        << "layer_order=" << normalizeLayerOrder(r.layerOrder) << "\n\n";
    out << "# Individual Tentacle Placement (0=UpperRight, 1=UpperLeft, 2=MidLeftSpiral, 3=LowerRight, 4=LowerLeft)\n";
    for (int i = 0; i < 5; ++i) {
        out << "t" << i << "_x=" << r.tentX[i] << "\n"
            << "t" << i << "_y=" << r.tentY[i] << "\n"
            << "t" << i << "_ang=" << r.tentAng[i] << "\n"
            << "t" << i << "_scale=" << r.tentScale[i] << "\n";
    }
    out << "\n"
        << "breath_x=" << r.breathX << "\n"
        << "breath_y=" << r.breathY << "\n"
        << "skin_r=" << (int)std::round(r.skinR * 255.0f) << "\n"
        << "skin_g=" << (int)std::round(r.skinG * 255.0f) << "\n"
        << "skin_b=" << (int)std::round(r.skinB * 255.0f) << "\n"
        << "lash_r=" << (int)std::round(r.lashR * 255.0f) << "\n"
        << "lash_g=" << (int)std::round(r.lashG * 255.0f) << "\n"
        << "lash_b=" << (int)std::round(r.lashB * 255.0f) << "\n";
    return true;
}

// ============================================================================
// Windows WASAPI Audio Engine (Desktop Stream Loopback + Microphone)
// ============================================================================

static std::string wideToUtf8(const wchar_t* wstr) {
    if (!wstr) return "";
    int len = WideCharToMultiByte(CP_UTF8, 0, wstr, -1, nullptr, 0, nullptr, nullptr);
    if (len <= 1) return "";
    std::string out(len - 1, '\0');
    WideCharToMultiByte(CP_UTF8, 0, wstr, -1, &out[0], len, nullptr, nullptr);
    return out;
}

static void audioThreadProc() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);

    const CLSID CLSID_MMDeviceEnumerator_ = __uuidof(MMDeviceEnumerator);
    const IID IID_IMMDeviceEnumerator_ = __uuidof(IMMDeviceEnumerator);
    const IID IID_IAudioClient_ = __uuidof(IAudioClient);
    const IID IID_IAudioCaptureClient_ = __uuidof(IAudioCaptureClient);

    float env = 0.0f;
    float prevEnv = 0.0f;
    float speechPeak = 1.0f;
    float vowelSmooth = 0.5f;
    float fricSmooth = 0.0f;
    float burstSmooth = 0.0f;

    // 1-pole filter states
    float hpPrevX = 0.0f, hpPrevY = 0.0f;
    float lpVoiceY = 0.0f;
    float lpLowMidY = 0.0f;
    float lpFricY = 0.0f;

    while (g_running.load()) {
        bool loopback = g_wantLoopback.load();
        g_audioReset.store(false);

        IMMDeviceEnumerator* enumerator = nullptr;
        IMMDevice* device = nullptr;
        IAudioClient* audioClient = nullptr;
        IAudioCaptureClient* captureClient = nullptr;
        WAVEFORMATEX* pwfx = nullptr;

        HRESULT hr = CoCreateInstance(CLSID_MMDeviceEnumerator_, nullptr, CLSCTX_ALL,
                                      IID_IMMDeviceEnumerator_, (void**)&enumerator);
        if (SUCCEEDED(hr) && enumerator) {
            hr = enumerator->GetDefaultAudioEndpoint(loopback ? eRender : eCapture, eConsole, &device);
        }

        std::string devName = loopback ? "Default Playback" : "Default Mic";
        if (SUCCEEDED(hr) && device) {
            IPropertyStore* props = nullptr;
            if (SUCCEEDED(device->OpenPropertyStore(STGM_READ, &props)) && props) {
                PROPVARIANT varName;
                PropVariantInit(&varName);
                if (SUCCEEDED(props->GetValue(PKEY_Device_FriendlyName, &varName)) && varName.vt == VT_LPWSTR) {
                    devName = wideToUtf8(varName.pwszVal);
                }
                PropVariantClear(&varName);
                props->Release();
            }
            hr = device->Activate(IID_IAudioClient_, CLSCTX_ALL, nullptr, (void**)&audioClient);
        }

        if (SUCCEEDED(hr) && audioClient) {
            hr = audioClient->GetMixFormat(&pwfx);
        }

        if (SUCCEEDED(hr) && audioClient && pwfx) {
            DWORD flags = loopback ? AUDCLNT_STREAMFLAGS_LOOPBACK : 0;
            REFERENCE_TIME bufDur = 300000; // 30 ms low-latency buffer
            hr = audioClient->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, bufDur, 0, pwfx, nullptr);
        }

        if (SUCCEEDED(hr) && audioClient) {
            hr = audioClient->GetService(IID_IAudioCaptureClient_, (void**)&captureClient);
        }
        if (SUCCEEDED(hr) && audioClient) {
            hr = audioClient->Start();
        }

        if (FAILED(hr) || !captureClient || !pwfx) {
            {
                std::lock_guard<std::mutex> lk(g_audioMtx);
                g_audio.active = false;
                g_audio.loopback = loopback;
                g_audio.deviceName = loopback ? "No Playback Device" : "No Mic Found";
                g_audio.level = 0.0f;
            }
            if (pwfx) CoTaskMemFree(pwfx);
            if (captureClient) captureClient->Release();
            if (audioClient) audioClient->Release();
            if (device) device->Release();
            if (enumerator) enumerator->Release();
            Sleep(400);
            continue;
        }

        bool isFloat = (pwfx->wFormatTag == WAVE_FORMAT_IEEE_FLOAT);
        if (pwfx->wFormatTag == WAVE_FORMAT_EXTENSIBLE && pwfx->cbSize >= 22) {
            auto* ext = reinterpret_cast<WAVEFORMATEXTENSIBLE*>(pwfx);
            if (IsEqualGUID(ext->SubFormat, KSDATAFORMAT_SUBTYPE_IEEE_FLOAT)) isFloat = true;
            else if (IsEqualGUID(ext->SubFormat, KSDATAFORMAT_SUBTYPE_PCM)) isFloat = false;
        }
        int channels = std::max(1, (int)pwfx->nChannels);
        float sr = (float)std::max(8000UL, pwfx->nSamplesPerSec);

        // Compute 1-pole filter coefficients for voice focus (280-3400 Hz), vowel split (950 Hz), and fricative band (>2400 Hz)
        float dt = 1.0f / sr;
        float hpAlpha = 1.0f / (1.0f + 2.0f * (float)M_PI * 280.0f * dt);
        float lpVoiceAlpha = (2.0f * (float)M_PI * 3400.0f * dt) / (1.0f + 2.0f * (float)M_PI * 3400.0f * dt);
        float lpLowAlpha = (2.0f * (float)M_PI * 950.0f * dt) / (1.0f + 2.0f * (float)M_PI * 950.0f * dt);
        float lpFricAlpha = (2.0f * (float)M_PI * 2400.0f * dt) / (1.0f + 2.0f * (float)M_PI * 2400.0f * dt);

        {
            std::lock_guard<std::mutex> lk(g_audioMtx);
            g_audio.active = true;
            g_audio.loopback = loopback;
            g_audio.deviceName = devName;
        }

        while (g_running.load() && !g_audioReset.load() && g_wantLoopback.load() == loopback) {
            UINT32 packetLen = 0;
            hr = captureClient->GetNextPacketSize(&packetLen);
            if (FAILED(hr)) break;

            bool gotAudio = false;
            double sumSq = 0.0;
            double lowSq = 0.0;
            double highSq = 0.0;
            double fricSq = 0.0;
            int totalSamples = 0;
            bool useVoiceFilter = g_voiceFilter.load();

            while (packetLen > 0) {
                BYTE* pData = nullptr;
                UINT32 numFrames = 0;
                DWORD flags = 0;
                hr = captureClient->GetBuffer(&pData, &numFrames, &flags, nullptr, nullptr);
                if (FAILED(hr)) break;

                if (!(flags & AUDCLNT_BUFFERFLAGS_SILENT) && pData && numFrames > 0) {
                    gotAudio = true;
                    for (UINT32 i = 0; i < numFrames; ++i) {
                        float mono = 0.0f;
                        if (isFloat) {
                            const float* fp = reinterpret_cast<const float*>(pData) + i * channels;
                            for (int c = 0; c < channels; ++c) mono += fp[c];
                        } else if (pwfx->wBitsPerSample == 16) {
                            const int16_t* sp = reinterpret_cast<const int16_t*>(pData) + i * channels;
                            for (int c = 0; c < channels; ++c) mono += sp[c] / 32768.0f;
                        }
                        mono /= (float)channels;

                        // Voice bandpass (280-3400 Hz)
                        float hp = hpAlpha * (hpPrevY + mono - hpPrevX);
                        hpPrevX = mono;
                        hpPrevY = hp;
                        lpVoiceY += lpVoiceAlpha * (hp - lpVoiceY);

                        float sig = useVoiceFilter ? lpVoiceY : mono;
                        sumSq += (double)sig * (double)sig;

                        // Split voice into low-mid (O/U) vs high-mid (A/E/Ee)
                        lpLowMidY += lpLowAlpha * (lpVoiceY - lpLowMidY);
                        float hiBand = lpVoiceY - lpLowMidY;
                        lowSq += (double)lpLowMidY * (double)lpLowMidY;
                        highSq += (double)hiBand * (double)hiBand;

                        // High-frequency fricative energy (>2400 Hz) for F/V/S/Th detection
                        lpFricY += lpFricAlpha * (hp - lpFricY);
                        float fricBand = hp - lpFricY;
                        fricSq += (double)fricBand * (double)fricBand;
                    }
                    totalSamples += (int)numFrames;
                }

                captureClient->ReleaseBuffer(numFrames);
                hr = captureClient->GetNextPacketSize(&packetLen);
                if (FAILED(hr)) break;
            }

            float rms = (totalSamples > 0) ? (float)std::sqrt(sumSq / (double)totalSamples) : 0.0f;
            float gain = g_audioGain.load();
            float floor = g_noiseFloor.load();
            // Soft-knee noise gate + adaptive speech-peak normalization so even hot mic gains
            // preserve crisp syllable dips instead of pegging the mouth permanently wide open!
            float above = std::max(0.0f, rms - floor);
            float gateRamp = smoothstep(0.0f, std::max(0.003f, floor * 0.55f), above);
            float norm = above * gain * 3.4f * gateRamp;
            if (norm > 0.14f) {
                speechPeak += (norm - speechPeak) * ((norm > speechPeak) ? 0.14f : 0.005f);
            } else {
                speechPeak += (1.0f - speechPeak) * 0.003f;
            }
            speechPeak = std::max(1.0f, speechPeak);
            float dynNorm = norm / std::max(1.0f, 0.40f + speechPeak * 0.70f);
            float target = clampf(dynNorm / (1.0f + dynNorm * 0.32f), 0.0f, 1.0f);

            // Crisp syllable attack (~14 ms) & clean inter-syllable release (~34 ms) at ~125 Hz loop
            float alpha = (target > env) ? 0.45f : 0.22f;
            if (!gotAudio) alpha = 0.18f;
            env += (target - env) * alpha;
            if (env < 0.005f && target < 0.005f) env = 0.0f;

            float delta = std::max(0.0f, env - prevEnv);
            prevEnv = env;
            burstSmooth = clampf(burstSmooth * 0.86f + delta * 2.6f, 0.0f, 1.0f);

            // Voiced vowel balance (Oh/Ah/Ee) + Fricative consonant detector (F/V)
            float fricTarget = 0.0f;
            if (totalSamples > 0 && rms > std::max(0.002f, floor * 1.45f) && env > 0.07f) {
                float lowRms  = (float)std::sqrt(lowSq / (double)totalSamples);
                float highRms = (float)std::sqrt(highSq / (double)totalSamples);
                float fricRms = (float)std::sqrt(fricSq / (double)totalSamples);
                float fricRatio = fricRms / (lowRms + fricRms + 1e-5f);
                // Fricatives ("f"/"v"/"th"/"s") have strong >2400 Hz airflow relative to low-mid voiced tone
                fricTarget = clampf((fricRatio - 0.46f) * 2.6f, 0.0f, 1.0f);

                if (rms > std::max(0.003f, floor * 1.8f) && env > 0.12f) {
                    float ratio = highRms / (lowRms + highRms + 1e-5f);
                    // Ignore pure unvoiced sibilants so they don't spike vowel width
                    if (ratio < 0.85f && fricTarget < 0.74f) {
                        float vw = clampf((ratio - 0.24f) * 2.0f, 0.0f, 1.0f);
                        vowelSmooth += (vw - vowelSmooth) * 0.22f;
                    }
                }
            }
            float fricAlpha = (fricTarget > fricSmooth) ? 0.34f : 0.22f;
            fricSmooth += (fricTarget - fricSmooth) * fricAlpha;

            {
                std::lock_guard<std::mutex> lk(g_audioMtx);
                g_audio.level = env;
                g_audio.rawPeak = clampf(rms * gain * 3.2f, 0.0f, 1.0f);
                g_audio.vowelWidth = vowelSmooth;
                g_audio.fricative = fricSmooth;
                g_audio.burst = burstSmooth;
                g_audio.voiceFilter = useVoiceFilter;
            }

            Sleep(8);
        }

        audioClient->Stop();
        CoTaskMemFree(pwfx);
        captureClient->Release();
        audioClient->Release();
        device->Release();
        enumerator->Release();
    }

    CoUninitialize();
}

// ============================================================================
// Built-in HTTP + WebSocket Server (Port 8765) for Android Phone Face Tracker
// ============================================================================

static std::string base64Encode(const uint8_t* data, size_t len) {
    static const char* tbl = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((len + 2) / 3) * 4);
    for (size_t i = 0; i < len; i += 3) {
        uint32_t v = (uint32_t)data[i] << 16;
        if (i + 1 < len) v |= (uint32_t)data[i + 1] << 8;
        if (i + 2 < len) v |= (uint32_t)data[i + 2];
        out.push_back(tbl[(v >> 18) & 63]);
        out.push_back(tbl[(v >> 12) & 63]);
        out.push_back((i + 1 < len) ? tbl[(v >> 6) & 63] : '=');
        out.push_back((i + 2 < len) ? tbl[v & 63] : '=');
    }
    return out;
}

static std::string wsAcceptKey(const std::string& clientKey) {
    std::string combined = clientKey + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
    BCRYPT_ALG_HANDLE hAlg = nullptr;
    BCRYPT_HASH_HANDLE hHash = nullptr;
    uint8_t digest[20] = {};
    if (BCryptOpenAlgorithmProvider(&hAlg, BCRYPT_SHA1_ALGORITHM, nullptr, 0) == 0) {
        if (BCryptCreateHash(hAlg, &hHash, nullptr, 0, nullptr, 0, 0) == 0) {
            BCryptHashData(hHash, (PUCHAR)combined.data(), (ULONG)combined.size(), 0);
            BCryptFinishHash(hHash, digest, 20, 0);
            BCryptDestroyHash(hHash);
        }
        BCryptCloseAlgorithmProvider(hAlg, 0);
    }
    return base64Encode(digest, 20);
}

static bool extractJsonFloat(const std::string& s, const char* key, float& out) {
    std::string pat = std::string("\"") + key + "\":";
    size_t pos = s.find(pat);
    if (pos == std::string::npos) return false;
    pos += pat.size();
    while (pos < s.size() && (s[pos] == ' ' || s[pos] == '\t')) ++pos;
    char* endp = nullptr;
    float val = std::strtof(s.c_str() + pos, &endp);
    if (endp == s.c_str() + pos) return false;
    out = val;
    return true;
}

static bool sendAll(SOCKET s, const char* data, int len) {
    int sent = 0;
    while (sent < len) {
        int n = send(s, data + sent, len - sent, 0);
        if (n <= 0) return false;
        sent += n;
    }
    return true;
}

static bool recvExact(SOCKET s, uint8_t* dst, size_t len) {
    size_t got = 0;
    while (got < len && g_running.load()) {
        int n = recv(s, (char*)dst + got, (int)(len - got), 0);
        if (n == 0) return false; // Clean peer close
        if (n < 0) {
            int err = WSAGetLastError();
            if (err == WSAETIMEDOUT || err == WSAEINTR) continue; // Idle timeout is NOT a disconnect!
            return false;
        }
        got += (size_t)n;
    }
    return got == len;
}

static void wsSendText(SOCKET s, const std::string& msg) {
    std::vector<uint8_t> frame;
    frame.push_back(0x81); // FIN + Text
    if (msg.size() < 126) {
        frame.push_back((uint8_t)msg.size());
    } else {
        frame.push_back(126);
        frame.push_back((uint8_t)((msg.size() >> 8) & 0xFF));
        frame.push_back((uint8_t)(msg.size() & 0xFF));
    }
    frame.insert(frame.end(), msg.begin(), msg.end());
    sendAll(s, (const char*)frame.data(), (int)frame.size());
}

static std::string jsonEscape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (char c : s) {
        if (c == '\\') out += "\\\\";
        else if (c == '"') out += "\\\"";
        else if (c == '\n') out += "\\n";
        else if (c == '\t') out += "\\t";
        else if ((unsigned char)c >= 32) out += c;
    }
    return out;
}

static bool extractJsonStringAt(const std::string& json, size_t startPos, const char* key, std::string& out, size_t* endPos = nullptr) {
    std::string pat = std::string("\"") + key + "\"";
    size_t pos = json.find(pat, startPos);
    if (pos == std::string::npos) return false;
    pos = json.find(':', pos + pat.size());
    if (pos == std::string::npos) return false;
    pos++;
    while (pos < json.size() && (json[pos] == ' ' || json[pos] == '\t' || json[pos] == '\r' || json[pos] == '\n')) pos++;
    if (pos >= json.size() || json[pos] != '"') return false;
    pos++;
    std::string val;
    while (pos < json.size() && json[pos] != '"') {
        if (json[pos] == '\\' && pos + 1 < json.size()) {
            char esc = json[++pos];
            if (esc == 'n') val.push_back('\n');
            else if (esc == 'r') { /* skip CR */ }
            else if (esc == 't') val.push_back('\t');
            else val.push_back(esc);
            pos++;
        } else {
            val.push_back(json[pos++]);
        }
    }
    if (endPos) *endPos = (pos < json.size()) ? (pos + 1) : pos;
    out = val;
    return true;
}

static bool extractJsonString(const std::string& json, const char* key, std::string& out) {
    return extractJsonStringAt(json, 0, key, out, nullptr);
}

static float getProcessRamMB();

static std::string buildAvatarsJson() {
    std::string curAv;
    { std::lock_guard<std::mutex> lk(g_rigMtx); curAv = g_activeAvatar; }
    auto avs = listAvailableAvatars();
    std::ostringstream js;
    js << "{\"active\":\"" << jsonEscape(curAv) << "\",\"avatars\":[";
    for (size_t i = 0; i < avs.size(); ++i) {
        if (i > 0) js << ",";
        js << "{\"id\":\"" << jsonEscape(avs[i].id) << "\""
           << ",\"modular\":" << (avs[i].modular ? "true" : "false")
           << ",\"has_thumb\":" << (avs[i].hasThumb ? "true" : "false") << "}";
    }
    js << "]}";
    return js.str();
}

static std::string urlDecode(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%' && i + 2 < s.size()) {
            char hex[3] = { s[i+1], s[i+2], 0 };
            out.push_back((char)std::strtol(hex, nullptr, 16));
            i += 2;
        } else if (s[i] == '+') {
            out.push_back(' ');
        } else {
            out.push_back(s[i]);
        }
    }
    return out;
}

static std::string getQueryParam(const std::string& path, const std::string& key) {
    size_t q = path.find('?');
    if (q == std::string::npos) return "";
    std::string qs = path.substr(q + 1);
    std::string pat = key + "=";
    size_t pos = 0;
    while (pos < qs.size()) {
        size_t amp = qs.find('&', pos);
        std::string pair = (amp == std::string::npos) ? qs.substr(pos) : qs.substr(pos, amp - pos);
        if (pair.rfind(pat, 0) == 0) return urlDecode(pair.substr(pat.size()));
        if (amp == std::string::npos) break;
        pos = amp + 1;
    }
    return "";
}

static std::string buildConfigJson() {
    RigConfig r;
    std::string curAv;
    { std::lock_guard<std::mutex> lk(g_rigMtx); r = g_rig; curAv = g_activeAvatar; }
    std::string dev;
    float lvl = 0.0f;
    { std::lock_guard<std::mutex> lk(g_audioMtx); dev = g_audio.deviceName; lvl = g_audio.level; }

    std::ostringstream js;
    js << "{"
       << "\"active_avatar\":\"" << jsonEscape(curAv) << "\""
       << ",\"head_off_x\":" << r.headOffX
       << ",\"head_off_y\":" << r.headOffY
       << ",\"head_scale\":" << r.headScale
       << ",\"head_rot_deg\":" << r.headRotDeg
       << ",\"head_pivot_x\":" << r.headPivotX
       << ",\"head_pivot_y\":" << r.headPivotY
       << ",\"face_angle_deg\":" << r.faceAngleDeg
       << ",\"eye_l_x\":" << r.eyeLX
       << ",\"eye_l_y\":" << r.eyeLY
       << ",\"eye_l_w\":" << r.eyeLW
       << ",\"eye_l_h\":" << r.eyeLH
       << ",\"eye_r_x\":" << r.eyeRX
       << ",\"eye_r_y\":" << r.eyeRY
       << ",\"eye_r_w\":" << r.eyeRW
       << ",\"eye_r_h\":" << r.eyeRH
       << ",\"mouth_x\":" << r.mouthX
       << ",\"mouth_y\":" << r.mouthY
       << ",\"mouth_w\":" << r.mouthW
       << ",\"mouth_h\":" << r.mouthH
       << ",\"cheek_l_x\":" << r.cheekLX
       << ",\"cheek_l_y\":" << r.cheekLY
       << ",\"cheek_r_x\":" << r.cheekRX
       << ",\"cheek_r_y\":" << r.cheekRY
       << ",\"blush_scale\":" << r.blushScale
       << ",\"audio_gain\":" << g_audioGain.load()
       << ",\"noise_floor\":" << g_noiseFloor.load()
       << ",\"head_motion\":" << r.headMotion
       << ",\"head_yaw\":" << r.headYaw
       << ",\"body_bounce\":" << r.bodyBounce
       << ",\"link_head_body\":" << (r.linkHeadBody ? 1 : 0)
       << ",\"tentacle_speed\":" << r.tentacleSpeed
       << ",\"tentacle_scale\":" << r.tentacleScale
       << ",\"tentacle_off_x\":" << r.tentacleOffX
       << ",\"tentacle_off_y\":" << r.tentacleOffY
       << ",\"tentacle_spread\":" << r.tentacleSpread
       << ",\"tentacle_color\":\"" << jsonEscape(r.tentacleColor) << "\""
       << ",\"tentacle_colors\":[";
    auto tCols = listAvailableTentacleColors();
    for (size_t i = 0; i < tCols.size(); ++i) {
        if (i > 0) js << ",";
        js << "\"" << jsonEscape(tCols[i]) << "\"";
    }
    js << "],\"fx_custom_packs\":[";
    auto fxCust = listFxPacksInDir("assets/fx", true);
    for (size_t i = 0; i < fxCust.size(); ++i) {
        if (i > 0) js << ",";
        js << "\"" << jsonEscape(fxCust[i]) << "\"";
    }
    js << "],\"fx_builtin_packs\":[";
    auto fxBuilt = listFxPacksInDir("assets/tentacles", false);
    for (size_t i = 0; i < fxBuilt.size(); ++i) {
        if (i > 0) js << ",";
        js << "\"" << jsonEscape(fxBuilt[i]) << "\"";
    }
    js << "],\"fx_slots\":[";
    {
        std::lock_guard<std::mutex> lk(g_rigMtx);
        for (int i = 0; i < 5; ++i) {
            if (i > 0) js << ",";
            js << "{\"slot\":" << i
               << ",\"active\":" << (g_fxSlots[i].active ? "true" : "false")
               << ",\"flip\":" << (g_fxSlots[i].flipX ? "true" : "false")
               << ",\"name\":\"" << jsonEscape(g_fxSlots[i].name) << "\"}";
        }
    }
    js << "]"
       << ",\"blink_thresh\":" << r.blinkThresh;
    for (int i = 0; i < 5; ++i) {
        js << ",\"t" << i << "_x\":" << r.tentX[i]
           << ",\"t" << i << "_y\":" << r.tentY[i]
           << ",\"t" << i << "_ang\":" << r.tentAng[i]
           << ",\"t" << i << "_scale\":" << r.tentScale[i];
    }
    js << ",\"wink_sens\":" << r.winkSens
       << ",\"smile_thresh\":" << r.smileThresh
       << ",\"seat\":\"" << jsonEscape(r.seat) << "\""
       << ",\"seat_off_x\":" << r.seatOffX
       << ",\"seat_off_y\":" << r.seatOffY
       << ",\"seat_scale\":" << r.seatScale
       << ",\"seats\":[";
    auto seats = listAvailableSeats();
    for (size_t i = 0; i < seats.size(); ++i) {
        if (i > 0) js << ",";
        js << "\"" << jsonEscape(seats[i]) << "\"";
    }
    js << "]"
       << ",\"layer_order\":\"" << jsonEscape(normalizeLayerOrder(r.layerOrder)) << "\""
       << ",\"loopback\":" << (g_wantLoopback.load() ? 1 : 0)
       << ",\"voice_filter\":" << (g_voiceFilter.load() ? 1 : 0)
       << ",\"mood\":" << g_mood.load()
       << ",\"bg_mode\":" << g_bgMode.load()
       << ",\"show_hud\":" << (g_showHud.load() ? 1 : 0)
       << ",\"show_tentacles\":" << (g_showTentacles.load() ? 1 : 0)
       << ",\"always_on_top\":" << (g_alwaysOnTop.load() ? 1 : 0)
       << ",\"keep_alive_minimize\":" << (g_keepAliveMinimize.load() ? 1 : 0)
       << ",\"freeze_motion\":" << (g_freezeMotion.load() ? 1 : 0)
       << ",\"test_eye\":" << g_testEye.load()
       << ",\"test_mouth\":" << g_testMouth.load()
       << ",\"audio_level\":" << lvl
       << ",\"ram_mb\":" << getProcessRamMB()
       << ",\"device_name\":\"" << jsonEscape(dev) << "\""
       << "}";
    return js.str();
}

static void applyConfigJson(const std::string& body) {
    float v = 0.0f;
    {
        std::lock_guard<std::mutex> lk(g_rigMtx);
        if (extractJsonFloat(body, "head_off_x", v)) g_rig.headOffX = clampf(v, -0.35f, 0.35f);
        if (extractJsonFloat(body, "head_off_y", v)) g_rig.headOffY = clampf(v, -0.35f, 0.35f);
        if (extractJsonFloat(body, "head_scale", v)) g_rig.headScale = clampf(v, 0.50f, 1.60f);
        if (extractJsonFloat(body, "head_rot_deg", v)) g_rig.headRotDeg = clampf(v, -35.0f, 35.0f);
        if (extractJsonFloat(body, "head_pivot_x", v)) g_rig.headPivotX = clampf(v, 0.05f, 0.95f);
        if (extractJsonFloat(body, "head_pivot_y", v)) g_rig.headPivotY = clampf(v, 0.02f, 0.95f);
        if (extractJsonFloat(body, "face_angle_deg", v)) g_rig.faceAngleDeg = clampf(v, -45.0f, 45.0f);
        if (extractJsonFloat(body, "eye_l_x", v)) g_rig.eyeLX = clampf(v, 0.05f, 0.95f);
        if (extractJsonFloat(body, "eye_l_y", v)) g_rig.eyeLY = clampf(v, 0.02f, 0.95f);
        if (extractJsonFloat(body, "eye_l_w", v)) g_rig.eyeLW = clampf(v, 0.01f, 0.30f);
        if (extractJsonFloat(body, "eye_l_h", v)) g_rig.eyeLH = clampf(v, 0.004f, 0.25f);
        if (extractJsonFloat(body, "eye_r_x", v)) g_rig.eyeRX = clampf(v, 0.05f, 0.95f);
        if (extractJsonFloat(body, "eye_r_y", v)) g_rig.eyeRY = clampf(v, 0.02f, 0.95f);
        if (extractJsonFloat(body, "eye_r_w", v)) g_rig.eyeRW = clampf(v, 0.01f, 0.30f);
        if (extractJsonFloat(body, "eye_r_h", v)) g_rig.eyeRH = clampf(v, 0.004f, 0.25f);
        if (extractJsonFloat(body, "mouth_x", v)) g_rig.mouthX = clampf(v, 0.05f, 0.95f);
        if (extractJsonFloat(body, "mouth_y", v)) g_rig.mouthY = clampf(v, 0.02f, 0.95f);
        if (extractJsonFloat(body, "mouth_w", v)) g_rig.mouthW = clampf(v, 0.01f, 0.30f);
        if (extractJsonFloat(body, "mouth_h", v)) g_rig.mouthH = clampf(v, 0.004f, 0.25f);
        if (extractJsonFloat(body, "cheek_l_x", v)) g_rig.cheekLX = clampf(v, 0.05f, 0.95f);
        if (extractJsonFloat(body, "cheek_l_y", v)) g_rig.cheekLY = clampf(v, 0.02f, 0.95f);
        if (extractJsonFloat(body, "cheek_r_x", v)) g_rig.cheekRX = clampf(v, 0.05f, 0.95f);
        if (extractJsonFloat(body, "cheek_r_y", v)) g_rig.cheekRY = clampf(v, 0.02f, 0.95f);
        if (extractJsonFloat(body, "blush_scale", v)) g_rig.blushScale = clampf(v, 0.0f, 2.5f);
        if (extractJsonFloat(body, "head_motion", v)) g_rig.headMotion = clampf(v, 0.0f, 2.5f);
        if (extractJsonFloat(body, "head_yaw", v)) g_rig.headYaw = clampf(v, 0.0f, 2.0f);
        if (extractJsonFloat(body, "body_bounce", v)) g_rig.bodyBounce = clampf(v, 0.0f, 2.5f);
        if (extractJsonFloat(body, "link_head_body", v)) g_rig.linkHeadBody = (v >= 0.5f);
        if (extractJsonFloat(body, "tentacle_speed", v)) g_rig.tentacleSpeed = clampf(v, 0.0f, 3.0f);
        if (extractJsonFloat(body, "tentacle_scale", v)) g_rig.tentacleScale = clampf(v, 0.0f, 3.5f);
        if (extractJsonFloat(body, "tentacle_off_x", v)) g_rig.tentacleOffX = clampf(v, -1.50f, 1.50f);
        if (extractJsonFloat(body, "tentacle_off_y", v)) g_rig.tentacleOffY = clampf(v, -1.50f, 1.50f);
        if (extractJsonFloat(body, "tentacle_spread", v)) g_rig.tentacleSpread = clampf(v, -1.00f, 1.00f);
        std::string tcVal;
        if (extractJsonString(body, "tentacle_color", tcVal)) {
            std::string clean = sanitizeSeatName(tcVal);
            if (clean != "none" && clean != g_rig.tentacleColor) {
                g_rig.tentacleColor = clean;
                g_needTentacleReload.store(true);
            }
        }
        if (extractJsonFloat(body, "blink_thresh", v)) g_rig.blinkThresh = clampf(v, 0.25f, 0.90f);
        if (extractJsonFloat(body, "wink_sens", v)) g_rig.winkSens = clampf(v, 0.0f, 1.0f);
        if (extractJsonFloat(body, "smile_thresh", v)) g_rig.smileThresh = clampf(v, 0.10f, 0.85f);
        if (extractJsonFloat(body, "seat_off_x", v)) g_rig.seatOffX = clampf(v, -1.50f, 1.50f);
        if (extractJsonFloat(body, "seat_off_y", v)) g_rig.seatOffY = clampf(v, -1.50f, 1.50f);
        if (extractJsonFloat(body, "seat_scale", v)) g_rig.seatScale = clampf(v, 0.20f, 3.00f);
        for (int i = 0; i < 5; ++i) {
            char kbuf[16];
            std::snprintf(kbuf, sizeof(kbuf), "t%d_x", i);     if (extractJsonFloat(body, kbuf, v)) g_rig.tentX[i] = clampf(v, -2.50f, 2.50f);
            std::snprintf(kbuf, sizeof(kbuf), "t%d_y", i);     if (extractJsonFloat(body, kbuf, v)) g_rig.tentY[i] = clampf(v, -2.50f, 2.50f);
            std::snprintf(kbuf, sizeof(kbuf), "t%d_ang", i);   if (extractJsonFloat(body, kbuf, v)) g_rig.tentAng[i] = clampf(v, -180.0f, 180.0f);
            std::snprintf(kbuf, sizeof(kbuf), "t%d_scale", i); if (extractJsonFloat(body, kbuf, v)) g_rig.tentScale[i] = clampf(v, 0.0f, 5.0f);
        }
        std::string sVal;
        if (extractJsonString(body, "seat", sVal)) {
            std::string clean = sanitizeSeatName(sVal);
            if (clean != g_rig.seat) {
                g_rig.seat = clean;
                g_needSeatReload.store(true);
            }
        }
        std::string loVal;
        if (extractJsonString(body, "layer_order", loVal)) {
            g_rig.layerOrder = normalizeLayerOrder(loVal);
        }
    }
    if (extractJsonFloat(body, "audio_gain", v)) g_audioGain.store(clampf(v, 0.3f, 14.0f));
    if (extractJsonFloat(body, "noise_floor", v)) g_noiseFloor.store(clampf(v, 0.0f, 0.20f));
    if (extractJsonFloat(body, "loopback", v)) {
        bool want = (v >= 0.5f);
        if (want != g_wantLoopback.load()) { g_wantLoopback.store(want); g_audioReset.store(true); }
    }
    if (extractJsonFloat(body, "voice_filter", v)) g_voiceFilter.store(v >= 0.5f);
    if (extractJsonFloat(body, "mood", v)) g_mood.store((int)clampf(v, 1.0f, 5.0f));
    if (extractJsonFloat(body, "bg_mode", v)) {
        int m = (int)clampf(v, 0.0f, 2.0f);
        if (m != g_bgMode.load()) { g_bgMode.store(m); g_bgDirty.store(true); }
    }
    if (extractJsonFloat(body, "show_hud", v)) g_showHud.store(v >= 0.5f);
    if (extractJsonFloat(body, "show_tentacles", v)) {
        bool on = (v >= 0.5f);
        if (on) {
            std::lock_guard<std::mutex> lk(g_rigMtx);
            if (g_rig.tentacleScale <= 0.05f) g_rig.tentacleScale = 0.82f;
        }
        g_showTentacles.store(on);
    }
    if (extractJsonFloat(body, "always_on_top", v)) {
        bool on = (v >= 0.5f);
        if (on != g_alwaysOnTop.load()) {
            g_alwaysOnTop.store(on);
            g_topmostDirty.store(true);
            saveAppConfig();
        }
    }
    if (extractJsonFloat(body, "keep_alive_minimize", v)) {
        bool on = (v >= 0.5f);
        if (on != g_keepAliveMinimize.load()) {
            g_keepAliveMinimize.store(on);
            saveAppConfig();
        }
    }
    if (extractJsonFloat(body, "freeze_motion", v)) g_freezeMotion.store(v >= 0.5f);
    if (extractJsonFloat(body, "test_eye", v)) g_testEye.store((int)clampf(v, -1.0f, 5.0f));
    if (extractJsonFloat(body, "test_mouth", v)) g_testMouth.store((int)clampf(v, -1.0f, 10.0f));
    if (extractJsonFloat(body, "highlight_fx", v)) {
        int s = (int)v;
        if (s >= 0 && s < 5) {
            g_fxHighlightSlot.store(s);
            g_fxHighlightUntil.store(nowSeconds() + 2.6);
        } else {
            g_fxHighlightSlot.store(-1);
            g_fxHighlightUntil.store(0.0);
        }
    }
}

static void sendHttpResp(SOCKET client, const char* status, const char* contentType, const std::string& body) {
    std::ostringstream resp;
    resp << "HTTP/1.1 " << status << "\r\n"
         << "Content-Type: " << contentType << "\r\n"
         << "Content-Length: " << body.size() << "\r\n"
         << "Cache-Control: no-cache\r\n"
         << "Connection: close\r\n\r\n"
         << body;
    std::string rs = resp.str();
    sendAll(client, rs.c_str(), (int)rs.size());
}

static std::pair<bool, std::string> runAdbReverse() {
    std::string adbPath = resolvePath("adb.exe");
    std::error_code ec;
    std::string cmd = std::filesystem::exists(adbPath, ec)
        ? ("\"" + adbPath + "\" reverse tcp:8765 tcp:8765")
        : std::string("adb reverse tcp:8765 tcp:8765");

    SECURITY_ATTRIBUTES sa = { sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE };
    HANDLE hRead = nullptr, hWrite = nullptr;
    CreatePipe(&hRead, &hWrite, &sa, 0);
    SetHandleInformation(hRead, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOA si = {};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = hWrite;
    si.hStdError = hWrite;

    PROCESS_INFORMATION pi = {};
    std::vector<char> cmdBuf(cmd.begin(), cmd.end());
    cmdBuf.push_back('\0');
    BOOL ok = CreateProcessA(nullptr, cmdBuf.data(), nullptr, nullptr, TRUE,
                             CREATE_NO_WINDOW, nullptr, g_exeDir.c_str(), &si, &pi);
    CloseHandle(hWrite);
    if (!ok) {
        CloseHandle(hRead);
        return {false, "adb.exe not found next to LiteVTuber.exe"};
    }

    DWORD waitRes = WaitForSingleObject(pi.hProcess, 6000);
    DWORD exitCode = 1;
    if (waitRes == WAIT_OBJECT_0) GetExitCodeProcess(pi.hProcess, &exitCode);
    else TerminateProcess(pi.hProcess, 1);

    std::string out;
    char tmp[256];
    DWORD avail = 0, readN = 0;
    while (PeekNamedPipe(hRead, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
        if (!ReadFile(hRead, tmp, std::min<DWORD>(sizeof(tmp) - 1, avail), &readN, nullptr) || readN == 0) break;
        out.append(tmp, readN);
    }
    CloseHandle(hRead);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);

    while (!out.empty() && (out.back() == '\r' || out.back() == '\n' || out.back() == ' ')) out.pop_back();
    if (exitCode == 0) {
        return {true, "Android USB tunnel active! Open http://localhost:8765 on your phone."};
    }
    if (out.empty()) out = "No authorized Android phone detected. Enable USB Debugging & tap Allow.";
    return {false, out};
}

// ============================================================================
// GitHub Releases Auto-Updater (Native WinHTTP, Zero External Dependencies)
// ============================================================================

struct SemVer { int major = 0, minor = 0, patch = 0; };

static SemVer parseSemver(const std::string& raw) {
    SemVer v;
    size_t i = 0;
    while (i < raw.size() && (raw[i] == 'v' || raw[i] == 'V' || raw[i] == ' ')) ++i;
    int parts[3] = {0, 0, 0};
    int p = 0;
    while (i < raw.size() && p < 3) {
        if (raw[i] >= '0' && raw[i] <= '9') {
            parts[p] = parts[p] * 10 + (raw[i] - '0');
            ++i;
        } else if (raw[i] == '.') {
            ++p; ++i;
        } else {
            break;
        }
    }
    v.major = parts[0]; v.minor = parts[1]; v.patch = parts[2];
    return v;
}

static bool isNewerVersion(const std::string& latest, const std::string& current) {
    SemVer a = parseSemver(latest);
    SemVer b = parseSemver(current);
    if (a.major != b.major) return a.major > b.major;
    if (a.minor != b.minor) return a.minor > b.minor;
    return a.patch > b.patch;
}

static std::wstring utf8ToWide(const std::string& s) {
    if (s.empty()) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), &w[0], n);
    return w;
}

static bool winhttpGetToString(const std::string& url, bool githubApiHeaders, std::string& outBody, DWORD& outStatus, std::string& errMsg) {
    outBody.clear();
    outStatus = 0;
    std::wstring wurl = utf8ToWide(url);
    wchar_t host[256] = {};
    wchar_t path[2048] = {};
    URL_COMPONENTSW uc = {};
    uc.dwStructSize = sizeof(uc);
    uc.lpszHostName = host; uc.dwHostNameLength = 256;
    uc.lpszUrlPath  = path; uc.dwUrlPathLength  = 2048;
    if (!WinHttpCrackUrl(wurl.c_str(), (DWORD)wurl.size(), 0, &uc)) {
        errMsg = "Invalid update URL";
        return false;
    }

    std::wstring ua = utf8ToWide(std::string("LiteVTuber/") + APP_VERSION);
    HINTERNET hSess = WinHttpOpen(ua.c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                  WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSess) { errMsg = "WinHttpOpen failed"; return false; }
    WinHttpSetTimeouts(hSess, 8000, 10000, 10000, 15000);
    DWORD redir = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
    WinHttpSetOption(hSess, WINHTTP_OPTION_REDIRECT_POLICY, &redir, sizeof(redir));

    HINTERNET hConn = WinHttpConnect(hSess, host, uc.nPort, 0);
    if (!hConn) { WinHttpCloseHandle(hSess); errMsg = "Could not connect to GitHub"; return false; }

    DWORD flags = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
    HINTERNET hReq = WinHttpOpenRequest(hConn, L"GET", path[0] ? path : L"/", nullptr,
                                        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
    if (!hReq) { WinHttpCloseHandle(hConn); WinHttpCloseHandle(hSess); errMsg = "Request creation failed"; return false; }

    const wchar_t* hdrs = githubApiHeaders
        ? L"Accept: application/vnd.github+json\r\nX-GitHub-Api-Version: 2022-11-28\r\n"
        : WINHTTP_NO_ADDITIONAL_HEADERS;
    BOOL ok = WinHttpSendRequest(hReq, hdrs, githubApiHeaders ? (DWORD)-1L : 0,
                                 WINHTTP_NO_REQUEST_DATA, 0, 0, 0)
           && WinHttpReceiveResponse(hReq, nullptr);
    if (!ok) {
        errMsg = "Network error contacting GitHub";
        WinHttpCloseHandle(hReq); WinHttpCloseHandle(hConn); WinHttpCloseHandle(hSess);
        return false;
    }

    DWORD statusLen = sizeof(outStatus);
    WinHttpQueryHeaders(hReq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                        WINHTTP_HEADER_NAME_BY_INDEX, &outStatus, &statusLen, WINHTTP_NO_HEADER_INDEX);

    char buf[8192];
    DWORD avail = 0, readN = 0;
    while (WinHttpQueryDataAvailable(hReq, &avail) && avail > 0) {
        DWORD toRead = std::min<DWORD>(avail, sizeof(buf));
        if (!WinHttpReadData(hReq, buf, toRead, &readN) || readN == 0) break;
        outBody.append(buf, readN);
        if (outBody.size() > 2u * 1024u * 1024u) break;
    }

    WinHttpCloseHandle(hReq);
    WinHttpCloseHandle(hConn);
    WinHttpCloseHandle(hSess);
    return true;
}

static bool winhttpDownloadToFile(const std::string& url, const std::string& filePath, std::string& errMsg) {
    std::wstring wurl = utf8ToWide(url);
    wchar_t host[256] = {};
    wchar_t path[4096] = {};
    URL_COMPONENTSW uc = {};
    uc.dwStructSize = sizeof(uc);
    uc.lpszHostName = host; uc.dwHostNameLength = 256;
    uc.lpszUrlPath  = path; uc.dwUrlPathLength  = 4096;
    if (!WinHttpCrackUrl(wurl.c_str(), (DWORD)wurl.size(), 0, &uc)) {
        errMsg = "Invalid download URL";
        return false;
    }

    std::wstring ua = utf8ToWide(std::string("LiteVTuber/") + APP_VERSION);
    HINTERNET hSess = WinHttpOpen(ua.c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                  WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSess) { errMsg = "WinHttpOpen failed"; return false; }
    WinHttpSetTimeouts(hSess, 10000, 15000, 15000, 60000);
    DWORD redir = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
    WinHttpSetOption(hSess, WINHTTP_OPTION_REDIRECT_POLICY, &redir, sizeof(redir));

    HINTERNET hConn = WinHttpConnect(hSess, host, uc.nPort, 0);
    if (!hConn) { WinHttpCloseHandle(hSess); errMsg = "Could not connect to download host"; return false; }

    DWORD flags = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
    HINTERNET hReq = WinHttpOpenRequest(hConn, L"GET", path[0] ? path : L"/", nullptr,
                                        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
    if (!hReq) { WinHttpCloseHandle(hConn); WinHttpCloseHandle(hSess); errMsg = "Download request failed"; return false; }

    BOOL ok = WinHttpSendRequest(hReq, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                                 WINHTTP_NO_REQUEST_DATA, 0, 0, 0)
           && WinHttpReceiveResponse(hReq, nullptr);
    if (!ok) {
        errMsg = "Network error downloading update";
        WinHttpCloseHandle(hReq); WinHttpCloseHandle(hConn); WinHttpCloseHandle(hSess);
        return false;
    }

    DWORD status = 0, statusLen = sizeof(status);
    WinHttpQueryHeaders(hReq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                        WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusLen, WINHTTP_NO_HEADER_INDEX);
    if (status < 200 || status >= 300) {
        errMsg = "Download failed (HTTP " + std::to_string(status) + ")";
        WinHttpCloseHandle(hReq); WinHttpCloseHandle(hConn); WinHttpCloseHandle(hSess);
        return false;
    }

    uint64_t totalLen = 0;
    wchar_t clBuf[64] = {};
    DWORD clSize = sizeof(clBuf);
    if (WinHttpQueryHeaders(hReq, WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_HEADER_NAME_BY_INDEX,
                            clBuf, &clSize, WINHTTP_NO_HEADER_INDEX)) {
        totalLen = _wcstoui64(clBuf, nullptr, 10);
    }

    std::ofstream out(filePath, std::ios::binary | std::ios::trunc);
    if (!out.good()) {
        errMsg = "Could not write temp update zip";
        WinHttpCloseHandle(hReq); WinHttpCloseHandle(hConn); WinHttpCloseHandle(hSess);
        return false;
    }

    char buf[32768];
    DWORD avail = 0, readN = 0;
    uint64_t downloaded = 0;
    while (WinHttpQueryDataAvailable(hReq, &avail) && avail > 0) {
        DWORD toRead = std::min<DWORD>(avail, sizeof(buf));
        if (!WinHttpReadData(hReq, buf, toRead, &readN) || readN == 0) break;
        out.write(buf, (std::streamsize)readN);
        downloaded += readN;
        if (totalLen > 0) {
            int pct = (int)std::min<uint64_t>(98, (downloaded * 98) / totalLen);
            std::lock_guard<std::mutex> lk(g_updMtx);
            g_upd.progressPct = pct;
        }
    }
    out.close();

    WinHttpCloseHandle(hReq);
    WinHttpCloseHandle(hConn);
    WinHttpCloseHandle(hSess);

    if (downloaded < 32768) {
        errMsg = "Downloaded file is too small or incomplete";
        return false;
    }
    return true;
}

static std::string findReleaseZipUrl(const std::string& json) {
    size_t assetsPos = json.find("\"assets\"");
    if (assetsPos == std::string::npos) return "";
    size_t cursor = assetsPos;
    std::string fallbackZip;
    std::string url;
    while (extractJsonStringAt(json, cursor, "browser_download_url", url, &cursor)) {
        std::string low = url;
        std::transform(low.begin(), low.end(), low.begin(), [](unsigned char c){ return (char)std::tolower(c); });
        if (low.size() > 4 && low.substr(low.size() - 4) == ".zip") {
            if (low.find("litevtuber") != std::string::npos || low.find("win") != std::string::npos) {
                return url;
            }
            if (fallbackZip.empty()) fallbackZip = url;
        }
    }
    return fallbackZip;
}

static std::string buildUpdateJson() {
    UpdateState u;
    { std::lock_guard<std::mutex> lk(g_updMtx); u = g_upd; }
    if (u.repo.empty() && u.status == "idle") u.status = "unconfigured";
    std::ostringstream js;
    js << "{\"version\":\"" << APP_VERSION << "\""
       << ",\"repo\":\"" << jsonEscape(u.repo) << "\""
       << ",\"status\":\"" << jsonEscape(u.status) << "\""
       << ",\"latest_version\":\"" << jsonEscape(u.latestVersion) << "\""
       << ",\"download_url\":\"" << jsonEscape(u.downloadUrl) << "\""
       << ",\"release_url\":\"" << jsonEscape(u.releaseUrl) << "\""
       << ",\"notes\":\"" << jsonEscape(u.notes) << "\""
       << ",\"message\":\"" << jsonEscape(u.message) << "\""
       << ",\"progress_pct\":" << u.progressPct
       << "}";
    return js.str();
}

static void startUpdateCheckAsync(bool silent) {
    std::string repo;
    {
        std::lock_guard<std::mutex> lk(g_updMtx);
        if (g_upd.status == "checking" || g_upd.status == "downloading" || g_upd.status == "installing") return;
        repo = g_upd.repo;
        if (repo.empty()) {
            g_upd.status = "unconfigured";
            g_upd.message = "Set your GitHub repo (owner/repo) to enable automatic updates.";
            return;
        }
        g_upd.status = "checking";
        g_upd.message = "Checking GitHub Releases...";
        g_upd.progressPct = 0;
    }

    std::thread([repo, silent]() {
        std::string apiUrl = "https://api.github.com/repos/" + repo + "/releases/latest";
        std::string body, err;
        DWORD httpStatus = 0;
        bool ok = winhttpGetToString(apiUrl, true, body, httpStatus, err);

        std::lock_guard<std::mutex> lk(g_updMtx);
        if (!ok) {
            g_upd.status = silent ? "idle" : "error";
            g_upd.message = silent ? "" : err;
            return;
        }
        if (httpStatus == 404) {
            g_upd.status = silent ? "idle" : "error";
            g_upd.message = silent ? "" : ("No published GitHub Release found for " + repo + " (or repo is private).");
            return;
        }
        if (httpStatus == 403) {
            g_upd.status = silent ? "idle" : "error";
            g_upd.message = silent ? "" : "GitHub API rate limit reached. Try again in a few minutes.";
            return;
        }
        if (httpStatus < 200 || httpStatus >= 300) {
            g_upd.status = silent ? "idle" : "error";
            g_upd.message = silent ? "" : ("GitHub API returned HTTP " + std::to_string(httpStatus));
            return;
        }

        std::string tag, htmlUrl, notes;
        if (!extractJsonString(body, "tag_name", tag) || tag.empty()) {
            g_upd.status = "error";
            g_upd.message = "Could not parse release tag from GitHub response.";
            return;
        }
        extractJsonString(body, "html_url", htmlUrl);
        extractJsonString(body, "body", notes);
        if (notes.size() > 2000) notes = notes.substr(0, 2000) + "...";
        std::string zipUrl = findReleaseZipUrl(body);

        std::string cleanTag = tag;
        if (!cleanTag.empty() && (cleanTag[0] == 'v' || cleanTag[0] == 'V')) cleanTag = cleanTag.substr(1);

        g_upd.latestVersion = cleanTag;
        g_upd.releaseUrl = htmlUrl;
        g_upd.downloadUrl = zipUrl;
        g_upd.notes = notes;

        if (isNewerVersion(cleanTag, APP_VERSION)) {
            g_upd.status = "available";
            g_upd.message = zipUrl.empty()
                ? ("Update v" + cleanTag + " is available on GitHub (no .zip asset attached).")
                : ("Update v" + cleanTag + " is ready to install!");
        } else {
            g_upd.status = "up_to_date";
            g_upd.message = std::string("You are on the latest version (v") + APP_VERSION + ").";
        }
    }).detach();
}

static std::string psEscapeSingle(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (char c : s) {
        if (c == '\'') out += "''";
        else out.push_back(c);
    }
    return out;
}

static void startUpdateInstallAsync() {
    std::string url, latest;
    {
        std::lock_guard<std::mutex> lk(g_updMtx);
        if (g_upd.status == "downloading" || g_upd.status == "installing") return;
        url = g_upd.downloadUrl;
        latest = g_upd.latestVersion;
        if (url.empty()) {
            g_upd.status = "error";
            g_upd.message = "No downloadable .zip asset found in this release.";
            return;
        }
        g_upd.status = "downloading";
        g_upd.progressPct = 2;
        g_upd.message = "Downloading LiteVTuber v" + latest + "...";
    }

    std::thread([url, latest]() {
        char tmpDirBuf[MAX_PATH] = {};
        GetTempPathA(MAX_PATH, tmpDirBuf);
        std::string tmpDir(tmpDirBuf);
        if (!tmpDir.empty() && tmpDir.back() != '\\') tmpDir.push_back('\\');
        DWORD pid = GetCurrentProcessId();
        std::string zipPath = tmpDir + "LiteVTuber_update_" + std::to_string(pid) + ".zip";
        std::string psPath  = tmpDir + "LiteVTuber_apply_" + std::to_string(pid) + ".ps1";

        std::string err;
        if (!winhttpDownloadToFile(url, zipPath, err)) {
            std::lock_guard<std::mutex> lk(g_updMtx);
            g_upd.status = "error";
            g_upd.message = err;
            return;
        }

        // Verify ZIP header magic bytes (PK\x03\x04)
        {
            std::ifstream chk(zipPath, std::ios::binary);
            char magic[4] = {};
            chk.read(magic, 4);
            if (!(magic[0] == 'P' && magic[1] == 'K' && magic[2] == 3 && magic[3] == 4)) {
                DeleteFileA(zipPath.c_str());
                std::lock_guard<std::mutex> lk(g_updMtx);
                g_upd.status = "error";
                g_upd.message = "Downloaded file is not a valid ZIP archive.";
                return;
            }
        }

        std::string appDir = g_exeDir;
        while (!appDir.empty() && (appDir.back() == '\\' || appDir.back() == '/')) appDir.pop_back();

        // Write safe updater script that strictly preserves app.cfg, avatars/*, and custom fx/seats
        std::ostringstream ps;
        ps << "$ErrorActionPreference = 'SilentlyContinue'\n"
           << "$pidToWait = " << pid << "\n"
           << "$zipPath = '" << psEscapeSingle(zipPath) << "'\n"
           << "$appDir = '" << psEscapeSingle(appDir) << "'\n"
           << "$stage = Join-Path $env:TEMP ('LiteVTuber_stage_' + $pidToWait)\n"
           << "$deadline = (Get-Date).AddSeconds(20)\n"
           << "while ((Get-Process -Id $pidToWait -ErrorAction SilentlyContinue) -and ((Get-Date) -lt $deadline)) {\n"
           << "  Start-Sleep -Milliseconds 200\n"
           << "}\n"
           << "Start-Sleep -Milliseconds 350\n"
           << "if (Test-Path $stage) { Remove-Item $stage -Recurse -Force }\n"
           << "Expand-Archive -Path $zipPath -DestinationPath $stage -Force\n"
           << "$srcRoot = $stage\n"
           << "if (-not (Test-Path (Join-Path $srcRoot 'LiteVTuber.exe'))) {\n"
           << "  $sub = Get-ChildItem $stage -Directory | Where-Object { Test-Path (Join-Path $_.FullName 'LiteVTuber.exe') } | Select-Object -First 1\n"
           << "  if ($sub) { $srcRoot = $sub.FullName }\n"
           << "}\n"
           << "$exeSrc = Join-Path $srcRoot 'LiteVTuber.exe'\n"
           << "$exeDst = Join-Path $appDir 'LiteVTuber.exe'\n"
           << "if (Test-Path $exeSrc) {\n"
           << "  for ($i = 0; $i -lt 20; $i++) {\n"
           << "    try { Copy-Item $exeSrc $exeDst -Force -ErrorAction Stop; break } catch { Start-Sleep -Milliseconds 300 }\n"
           << "  }\n"
           << "}\n"
           << "$qsSrc = Join-Path $srcRoot 'Quick Start.html'\n"
           << "if (Test-Path $qsSrc) { Copy-Item $qsSrc (Join-Path $appDir 'Quick Start.html') -Force }\n"
           << "$useData = Test-Path (Join-Path $appDir 'data')\n"
           << "$webDst = if ($useData) { Join-Path $appDir 'data\\web' } else { Join-Path $appDir 'web' }\n"
           << "$assetsDst = if ($useData) { Join-Path $appDir 'data\\assets' } else { Join-Path $appDir 'assets' }\n"
           << "$binDst = if ($useData) { Join-Path $appDir 'data\\bin' } else { $appDir }\n"
           << "$webSrc = if (Test-Path (Join-Path $srcRoot 'data\\web')) { Join-Path $srcRoot 'data\\web' } else { Join-Path $srcRoot 'web' }\n"
           << "$assetsSrc = if (Test-Path (Join-Path $srcRoot 'data\\assets')) { Join-Path $srcRoot 'data\\assets' } else { Join-Path $srcRoot 'assets' }\n"
           << "$binSrc = if (Test-Path (Join-Path $srcRoot 'data\\bin')) { Join-Path $srcRoot 'data\\bin' } else { '' }\n"
           << "if (Test-Path $webSrc) {\n"
           << "  New-Item -ItemType Directory -Force -Path $webDst | Out-Null\n"
           << "  Copy-Item (Join-Path $webSrc '*') $webDst -Recurse -Force\n"
           << "}\n"
           << "if ($binSrc -and (Test-Path $binSrc)) {\n"
           << "  New-Item -ItemType Directory -Force -Path $binDst | Out-Null\n"
           << "  Copy-Item (Join-Path $binSrc '*') $binDst -Recurse -Force\n"
           << "}\n"
           << "if (Test-Path $assetsSrc) {\n"
           << "  New-Item -ItemType Directory -Force -Path $assetsDst | Out-Null\n"
           << "  foreach ($f in @('logo.png','litevtuber.ico')) {\n"
           << "    $p = Join-Path $assetsSrc $f\n"
           << "    if (Test-Path $p) { Copy-Item $p (Join-Path $assetsDst $f) -Force }\n"
           << "  }\n"
           << "  foreach ($lib in @('seats','fx','tentacles')) {\n"
           << "    $ls = Join-Path $assetsSrc $lib\n"
           << "    $ld = Join-Path $assetsDst $lib\n"
           << "    if (Test-Path $ls) {\n"
           << "      New-Item -ItemType Directory -Force -Path $ld | Out-Null\n"
           << "      Get-ChildItem $ls | ForEach-Object {\n"
           << "        $destItem = Join-Path $ld $_.Name\n"
           << "        if (-not (Test-Path $destItem)) { Copy-Item $_.FullName $destItem -Recurse -Force }\n"
           << "      }\n"
           << "    }\n"
           << "  }\n"
           << "  $avDst = Join-Path $assetsDst 'avatars'\n"
           << "  $avSrc = Join-Path $assetsSrc 'avatars'\n"
           << "  if (-not (Test-Path $avDst) -and (Test-Path $avSrc)) { Copy-Item $avSrc $avDst -Recurse -Force }\n"
           << "}\n"
           << "Remove-Item $stage -Recurse -Force -ErrorAction SilentlyContinue\n"
           << "Remove-Item $zipPath -Force -ErrorAction SilentlyContinue\n"
           << "if (Test-Path $exeDst) { Start-Process -FilePath $exeDst -WorkingDirectory $appDir }\n"
           << "Remove-Item $MyInvocation.MyCommand.Path -Force -ErrorAction SilentlyContinue\n";

        {
            std::ofstream pf(psPath, std::ios::binary | std::ios::trunc);
            if (!pf.good()) {
                std::lock_guard<std::mutex> lk(g_updMtx);
                g_upd.status = "error";
                g_upd.message = "Could not create updater script.";
                return;
            }
            std::string body = ps.str();
            pf.write(body.data(), (std::streamsize)body.size());
        }

        // Launch PowerShell cleanly via ShellExecuteExA (NOT DETACHED_PROCESS|CREATE_NO_WINDOW,
        // which causes .NET PowerShell to abort when spawned from a GUI subsystem app!)
        std::string psExe = "C:\\Windows\\System32\\WindowsPowerShell\\v1.0\\powershell.exe";
        {
            std::error_code ec;
            if (!std::filesystem::exists(psExe, ec)) psExe = "powershell.exe";
        }
        std::string psArgs = "-NoProfile -NonInteractive -ExecutionPolicy Bypass -WindowStyle Hidden -File \"" + psPath + "\"";
        SHELLEXECUTEINFOA sei = {};
        sei.cbSize = sizeof(sei);
        sei.fMask = SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
        sei.lpVerb = "open";
        sei.lpFile = psExe.c_str();
        sei.lpParameters = psArgs.c_str();
        sei.lpDirectory = tmpDir.c_str();
        sei.nShow = SW_HIDE;
        BOOL launched = ShellExecuteExA(&sei);
        if (!launched) {
            std::lock_guard<std::mutex> lk(g_updMtx);
            g_upd.status = "error";
            g_upd.message = "Could not start Windows PowerShell updater.";
            return;
        }

        {
            std::lock_guard<std::mutex> lk(g_updMtx);
            g_upd.status = "installing";
            g_upd.progressPct = 100;
            g_upd.message = "Installing v" + latest + " and restarting LiteVTuber...";
        }
        Sleep(700);
        g_running.store(false);
        if (g_mainHwnd) PostMessageW(g_mainHwnd, WM_CLOSE, 0, 0);
    }).detach();
}

static void handleClient(SOCKET client) {
    DWORD timeoutMs = 4000;
    setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, (const char*)&timeoutMs, sizeof(timeoutMs));

    std::string req;
    char buf[4096];
    size_t hdrEnd = std::string::npos;
    while (req.size() < 65536) {
        int n = recv(client, buf, sizeof(buf), 0);
        if (n <= 0) break;
        req.append(buf, n);
        hdrEnd = req.find("\r\n\r\n");
        if (hdrEnd != std::string::npos) break;
    }
    if (req.empty() || hdrEnd == std::string::npos) { closesocket(client); return; }

    // Parse HTTP method & path early so upload endpoints can accept up to 16 MB binary files
    std::string method, fullPath, routePath;
    {
        std::istringstream ls(req.substr(0, req.find("\r\n")));
        ls >> method >> fullPath;
        size_t q = fullPath.find('?');
        routePath = (q == std::string::npos) ? fullPath : fullPath.substr(0, q);
    }

    // If Content-Length is present, read the complete HTTP body
    size_t maxBody = (routePath == "/api/avatars/upload" || routePath == "/api/fx/upload" || routePath == "/api/seats/upload") ? (16u * 1024u * 1024u) : 65536u;
    size_t contentLen = 0;
    size_t clPos = req.find("Content-Length:");
    if (clPos == std::string::npos) clPos = req.find("content-length:");
    if (clPos != std::string::npos && clPos < hdrEnd) {
        contentLen = (size_t)std::strtoul(req.c_str() + clPos + 15, nullptr, 10);
        if (contentLen > maxBody) contentLen = maxBody;
    }
    size_t bodyStart = hdrEnd + 4;
    if (contentLen > 65536) {
        timeoutMs = 15000;
        setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, (const char*)&timeoutMs, sizeof(timeoutMs));
    }
    req.reserve(bodyStart + contentLen);
    while (req.size() < bodyStart + contentLen) {
        int n = recv(client, buf, sizeof(buf), 0);
        if (n <= 0) break;
        req.append(buf, n);
    }
    std::string reqBody = (req.size() > bodyStart) ? req.substr(bodyStart, std::min(contentLen, req.size() - bodyStart)) : "";

    // Check if WebSocket upgrade
    if (req.find("Upgrade: websocket") != std::string::npos ||
        req.find("Upgrade: WebSocket") != std::string::npos ||
        req.find("upgrade: websocket") != std::string::npos) {

        std::string key;
        size_t kp = req.find("Sec-WebSocket-Key:");
        if (kp == std::string::npos) kp = req.find("sec-websocket-key:");
        if (kp != std::string::npos) {
            kp += 18;
            while (kp < req.size() && req[kp] == ' ') ++kp;
            size_t ke = req.find("\r\n", kp);
            key = req.substr(kp, ke - kp);
        }
        std::string accept = wsAcceptKey(key);
        std::string resp =
            "HTTP/1.1 101 Switching Protocols\r\n"
            "Upgrade: websocket\r\n"
            "Connection: Upgrade\r\n"
            "Sec-WebSocket-Accept: " + accept + "\r\n\r\n";
        if (!sendAll(client, resp.c_str(), (int)resp.size())) {
            closesocket(client);
            return;
        }

        // Disable Nagle for minimal tracking latency
        int one = 1;
        setsockopt(client, IPPROTO_TCP, TCP_NODELAY, (const char*)&one, sizeof(one));
        timeoutMs = 2000;
        setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, (const char*)&timeoutMs, sizeof(timeoutMs));

        double fpsWindowStart = nowSeconds();
        int pktCount = 0;

        while (g_running.load()) {
            uint8_t hdr[2];
            if (!recvExact(client, hdr, 2)) break;
            uint8_t opcode = hdr[0] & 0x0F;
            bool masked = (hdr[1] & 0x80) != 0;
            uint64_t plen = hdr[1] & 0x7F;
            if (plen == 126) {
                uint8_t ext[2];
                if (!recvExact(client, ext, 2)) break;
                plen = ((uint64_t)ext[0] << 8) | ext[1];
            } else if (plen == 127) {
                uint8_t ext[8];
                if (!recvExact(client, ext, 8)) break;
                plen = 0;
                for (int i = 0; i < 8; ++i) plen = (plen << 8) | ext[i];
            }
            if (plen > 65536) break;

            uint8_t maskKey[4] = {};
            if (masked && !recvExact(client, maskKey, 4)) break;

            std::string payload((size_t)plen, '\0');
            if (plen > 0 && !recvExact(client, (uint8_t*)&payload[0], (size_t)plen)) break;
            if (masked) {
                for (size_t i = 0; i < payload.size(); ++i) payload[i] ^= maskKey[i & 3];
            }

            if (opcode == 0x8) break; // Close
            if (opcode == 0x9) { // Ping -> Pong
                uint8_t pong[2] = {0x8A, 0x00};
                sendAll(client, (const char*)pong, 2);
                continue;
            }
            if (opcode == 0x1 && !payload.empty()) {
                float ts = 0.0f;
                bool hasPose = (payload.find("\"y\":") != std::string::npos);
                if (hasPose) {
                    double t = nowSeconds();
                    pktCount++;
                    float curFps = -1.0f;
                    if (t - fpsWindowStart >= 0.5) {
                        curFps = (float)(pktCount / (t - fpsWindowStart));
                        pktCount = 0;
                        fpsWindowStart = t;
                    }

                    float y=0, p=0, r=0, bl=0, br=0, gx=0, gy=0, bw=0, jw=0, sm=0;
                    {
                        std::lock_guard<std::mutex> lk(g_trackMtx);
                        if (extractJsonFloat(payload, "y", y)) g_track.yaw = clampf(y, -1.0f, 1.0f);
                        if (extractJsonFloat(payload, "p", p)) g_track.pitch = clampf(p, -1.0f, 1.0f);
                        if (extractJsonFloat(payload, "r", r)) g_track.roll = clampf(r, -1.0f, 1.0f);
                        if (extractJsonFloat(payload, "bl", bl)) g_track.blinkL = clampf(bl, 0.0f, 1.0f);
                        if (extractJsonFloat(payload, "br", br)) g_track.blinkR = clampf(br, 0.0f, 1.0f);
                        if (extractJsonFloat(payload, "gx", gx)) g_track.gazeX = clampf(gx, -1.0f, 1.0f);
                        if (extractJsonFloat(payload, "gy", gy)) g_track.gazeY = clampf(gy, -1.0f, 1.0f);
                        if (extractJsonFloat(payload, "bw", bw)) g_track.brow = clampf(bw, 0.0f, 1.0f);
                        if (extractJsonFloat(payload, "jw", jw)) g_track.jaw = clampf(jw, 0.0f, 1.0f);
                        if (extractJsonFloat(payload, "sm", sm)) g_track.smile = clampf(sm, 0.0f, 1.0f);
                        g_track.connected = true;
                        g_track.lastPacketTime = t;
                        if (curFps > 0.0f) g_track.trackerFps = curFps;
                    }
                }
                if (extractJsonFloat(payload, "ts", ts) && ts > 0.0f) {
                    char ackBuf[64];
                    std::snprintf(ackBuf, sizeof(ackBuf), "{\"ack\":%.0f}", ts);
                    wsSendText(client, ackBuf);
                }
                if (g_needRecenter.exchange(false)) {
                    wsSendText(client, "{\"recenter\":1}");
                }
            }
        }
        closesocket(client);
        return;
    }

    std::string path = routePath;

    if (method == "GET" && path == "/api/config") {
        sendHttpResp(client, "200 OK", "application/json", buildConfigJson());
    } else if (method == "GET" && path == "/api/avatars") {
        sendHttpResp(client, "200 OK", "application/json", buildAvatarsJson());
    } else if (method == "GET" && path.rfind("/api/avatars/", 0) == 0 && path.size() > 19 && path.substr(path.size() - 6) == "/thumb") {
        std::string avId = sanitizeAvatarId(path.substr(13, path.size() - 19));
        std::string tp = avId.empty() ? "" : getAvatarThumbPath(avId);
        std::ifstream imgFile(tp, std::ios::binary);
        if (imgFile.good()) {
            std::ostringstream ss; ss << imgFile.rdbuf();
            sendHttpResp(client, "200 OK", "image/png", ss.str());
        } else {
            sendHttpResp(client, "404 Not Found", "text/plain", "");
        }
    } else if (method == "GET" && path.rfind("/api/avatars/", 0) == 0 && path.size() > 19 && path.substr(path.size() - 6) == "/files") {
        namespace fs = std::filesystem;
        std::string avId = sanitizeAvatarId(path.substr(13, path.size() - 19));
        std::vector<std::string> files;
        std::error_code ec;
        fs::path root(resolvePath("assets/avatars/" + avId));
        if (!avId.empty() && fs::exists(root, ec) && fs::is_directory(root, ec)) {
            auto scanDir = [&](const fs::path& d, const std::string& prefix) {
                if (!fs::exists(d, ec) || !fs::is_directory(d, ec)) return;
                for (const auto& entry : fs::directory_iterator(d, ec)) {
                    if (!entry.is_regular_file(ec)) continue;
                    std::string fn = entry.path().filename().string();
                    std::string low = fn;
                    std::transform(low.begin(), low.end(), low.begin(), [](unsigned char c){ return (char)std::tolower(c); });
                    if ((low.size() > 4 && low.substr(low.size() - 4) == ".png") || low == "rig.cfg") {
                        files.push_back(prefix + fn);
                    }
                }
            };
            scanDir(root, "");
            scanDir(root / "sprites", "sprites/");
            std::sort(files.begin(), files.end());
        }
        std::ostringstream js;
        js << "{\"id\":\"" << jsonEscape(avId) << "\",\"files\":[";
        for (size_t i = 0; i < files.size(); ++i) {
            if (i > 0) js << ",";
            js << "\"" << jsonEscape(files[i]) << "\"";
        }
        js << "]}";
        sendHttpResp(client, "200 OK", "application/json", js.str());
    } else if (method == "GET" && path.rfind("/api/avatars/", 0) == 0 && path.size() > 18 && path.substr(path.size() - 5) == "/file") {
        std::string avId = sanitizeAvatarId(path.substr(13, path.size() - 18));
        std::string rel = getQueryParam(fullPath, "path");
        for (char& c : rel) if (c == '\\') c = '/';
        bool safe = !avId.empty() && !rel.empty() && rel.find("..") == std::string::npos && rel[0] != '/';
        if (safe) {
            std::string low = rel;
            std::transform(low.begin(), low.end(), low.begin(), [](unsigned char c){ return (char)std::tolower(c); });
            if (!(low.size() > 4 && low.substr(low.size() - 4) == ".png") && low != "rig.cfg") safe = false;
        }
        if (!safe) {
            sendHttpResp(client, "400 Bad Request", "text/plain", "");
        } else {
            std::ifstream f(resolvePath("assets/avatars/" + avId + "/" + rel), std::ios::binary);
            if (f.good()) {
                std::ostringstream ss; ss << f.rdbuf();
                bool isCfg = (rel.size() >= 4 && rel.substr(rel.size() - 4) == ".cfg");
                sendHttpResp(client, "200 OK", isCfg ? "text/plain; charset=utf-8" : "image/png", ss.str());
            } else {
                sendHttpResp(client, "404 Not Found", "text/plain", "");
            }
        }
    } else if (method == "POST" && path == "/api/avatars/clear-sprites") {
        namespace fs = std::filesystem;
        std::string id;
        extractJsonString(reqBody, "id", id);
        id = sanitizeAvatarId(id);
        if (id.empty()) {
            sendHttpResp(client, "400 Bad Request", "application/json", "{\"ok\":false}");
        } else {
            std::error_code ec;
            fs::path spDir(resolvePath("assets/avatars/" + id + "/sprites"));
            if (fs::exists(spDir, ec) && fs::is_directory(spDir, ec)) {
                fs::remove_all(spDir, ec);
            }
            sendHttpResp(client, "200 OK", "application/json", "{\"ok\":true}");
        }
    } else if (method == "POST" && path == "/api/avatars/select") {
        std::string id;
        if (extractJsonString(reqBody, "id", id)) {
            std::string clean = sanitizeAvatarId(id);
            auto avs = listAvailableAvatars();
            bool exists = false;
            for (const auto& a : avs) if (a.id == clean) { exists = true; break; }
            if (exists) {
                { std::lock_guard<std::mutex> lk(g_rigMtx); g_activeAvatar = clean; }
                saveAppConfig();
                g_needReload.store(true);
                sendHttpResp(client, "200 OK", "application/json", "{\"ok\":true,\"active\":\"" + jsonEscape(clean) + "\"}");
            } else {
                sendHttpResp(client, "404 Not Found", "application/json", "{\"ok\":false,\"msg\":\"Avatar not found\"}");
            }
        } else {
            sendHttpResp(client, "400 Bad Request", "application/json", "{\"ok\":false,\"msg\":\"Missing id\"}");
        }
    } else if (method == "POST" && path == "/api/avatars/upload") {
        namespace fs = std::filesystem;
        std::string id = sanitizeAvatarId(getQueryParam(fullPath, "id"));
        std::string file = getQueryParam(fullPath, "file");
        // Normalize slashes and strictly validate target filename
        for (char& c : file) if (c == '\\') c = '/';
        bool safeFile = !file.empty() && file.find("..") == std::string::npos && file[0] != '/';
        if (safeFile) {
            std::string low = file;
            std::transform(low.begin(), low.end(), low.begin(), [](unsigned char c){ return (char)std::tolower(c); });
            bool allowedExt = (low.size() > 4 && low.substr(low.size() - 4) == ".png") || (low == "rig.cfg");
            bool allowedSub = (low == "avatar.png" || low == "rig.cfg" || low.rfind("sprites/", 0) == 0);
            if (!allowedExt || !allowedSub) safeFile = false;
            for (char c : file) {
                bool okC = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                           c == '_' || c == '-' || c == '.' || c == '/' || c == ' ';
                if (!okC) { safeFile = false; break; }
            }
        }
        if (id.empty() || !safeFile || reqBody.empty()) {
            sendHttpResp(client, "400 Bad Request", "application/json", "{\"ok\":false,\"msg\":\"Invalid avatar id or filename\"}");
        } else {
            std::error_code ec;
            fs::path targetPath(resolvePath("assets/avatars/" + id + "/" + file));
            fs::create_directories(targetPath.parent_path(), ec);
            std::ofstream out(targetPath, std::ios::binary | std::ios::trunc);
            if (out.good()) {
                out.write(reqBody.data(), (std::streamsize)reqBody.size());
                out.close();
                sendHttpResp(client, "200 OK", "application/json",
                             "{\"ok\":true,\"id\":\"" + jsonEscape(id) + "\",\"file\":\"" + jsonEscape(file) + "\"}");
            } else {
                sendHttpResp(client, "500 Internal Server Error", "application/json", "{\"ok\":false,\"msg\":\"Could not write file\"}");
            }
        }
    } else if (method == "POST" && path == "/api/avatars/duplicate") {
        namespace fs = std::filesystem;
        std::string srcId, dstId;
        extractJsonString(reqBody, "src", srcId);
        extractJsonString(reqBody, "dst", dstId);
        srcId = sanitizeAvatarId(srcId);
        dstId = sanitizeAvatarId(dstId);
        std::error_code ec;
        fs::path srcDir(resolvePath("assets/avatars/" + srcId));
        fs::path dstDir(resolvePath("assets/avatars/" + dstId));
        if (srcId.empty() || dstId.empty() || !fs::exists(srcDir, ec) || fs::exists(dstDir, ec)) {
            sendHttpResp(client, "400 Bad Request", "application/json", "{\"ok\":false,\"msg\":\"Invalid or duplicate avatar name\"}");
        } else {
            fs::copy(srcDir, dstDir, fs::copy_options::recursive, ec);
            if (!ec) {
                { std::lock_guard<std::mutex> lk(g_rigMtx); g_activeAvatar = dstId; }
                saveAppConfig();
                g_needReload.store(true);
                sendHttpResp(client, "200 OK", "application/json", "{\"ok\":true,\"active\":\"" + jsonEscape(dstId) + "\"}");
            } else {
                sendHttpResp(client, "500 Internal Server Error", "application/json", "{\"ok\":false,\"msg\":\"Copy failed\"}");
            }
        }
    } else if (method == "POST" && path == "/api/avatars/rename") {
        namespace fs = std::filesystem;
        std::string srcId, dstId;
        extractJsonString(reqBody, "src", srcId);
        extractJsonString(reqBody, "dst", dstId);
        srcId = sanitizeAvatarId(srcId);
        dstId = sanitizeAvatarId(dstId);
        std::error_code ec;
        fs::path srcDir(resolvePath("assets/avatars/" + srcId));
        fs::path srcPng(resolvePath("assets/avatars/" + srcId + ".png"));
        fs::path dstDir(resolvePath("assets/avatars/" + dstId));
        fs::path dstPng(resolvePath("assets/avatars/" + dstId + ".png"));
        bool hasSrcDir = !srcId.empty() && fs::exists(srcDir, ec) && fs::is_directory(srcDir, ec);
        bool hasSrcPng = !srcId.empty() && !hasSrcDir && fs::exists(srcPng, ec) && fs::is_regular_file(srcPng, ec);
        bool dstTaken  = !dstId.empty() && (fs::exists(dstDir, ec) || fs::exists(dstPng, ec));
        if (srcId.empty() || dstId.empty() || srcId == dstId || (!hasSrcDir && !hasSrcPng) || dstTaken) {
            sendHttpResp(client, "400 Bad Request", "application/json", "{\"ok\":false,\"msg\":\"Invalid or already-used avatar name\"}");
        } else {
            if (hasSrcDir) fs::rename(srcDir, dstDir, ec);
            else fs::rename(srcPng, dstPng, ec);
            if (!ec) {
                bool wasActive = false;
                {
                    std::lock_guard<std::mutex> lk(g_rigMtx);
                    if (g_activeAvatar == srcId) { g_activeAvatar = dstId; wasActive = true; }
                }
                if (wasActive) { saveAppConfig(); g_needReload.store(true); }
                sendHttpResp(client, "200 OK", "application/json", "{\"ok\":true,\"id\":\"" + jsonEscape(dstId) + "\"}");
            } else {
                sendHttpResp(client, "500 Internal Server Error", "application/json", "{\"ok\":false,\"msg\":\"Rename failed\"}");
            }
        }
    } else if (method == "POST" && path == "/api/avatars/delete") {
        namespace fs = std::filesystem;
        std::string id;
        extractJsonString(reqBody, "id", id);
        id = sanitizeAvatarId(id);
        auto avs = listAvailableAvatars();
        if (id.empty() || avs.size() <= 1) {
            sendHttpResp(client, "400 Bad Request", "application/json", "{\"ok\":false,\"msg\":\"Cannot delete the last avatar\"}");
        } else {
            std::error_code ec;
            fs::path pDir(resolvePath("assets/avatars/" + id));
            fs::path pPng(resolvePath("assets/avatars/" + id + ".png"));
            if (fs::exists(pDir, ec) && fs::is_directory(pDir, ec)) fs::remove_all(pDir, ec);
            else if (fs::exists(pPng, ec)) fs::remove(pPng, ec);
            std::string curAv;
            { std::lock_guard<std::mutex> lk(g_rigMtx); curAv = g_activeAvatar; }
            if (curAv == id) {
                auto rem = listAvailableAvatars();
                if (!rem.empty()) {
                    { std::lock_guard<std::mutex> lk(g_rigMtx); g_activeAvatar = rem[0].id; }
                    saveAppConfig();
                    g_needReload.store(true);
                }
            }
            sendHttpResp(client, "200 OK", "application/json", "{\"ok\":true}");
        }
    } else if (method == "POST" && path == "/api/avatars/open-folder") {
        namespace fs = std::filesystem;
        std::error_code ec;
        std::string dir = resolvePath("assets/avatars");
        fs::create_directories(fs::path(dir), ec);
        ShellExecuteA(nullptr, "open", dir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        sendHttpResp(client, "200 OK", "application/json", "{\"ok\":true}");
    } else if (method == "GET" && path == "/api/fx/slot-thumb") {
        int s = std::atoi(getQueryParam(fullPath, "slot").c_str());
        std::string rel;
        if (s >= 0 && s < 5) {
            std::lock_guard<std::mutex> lk(g_rigMtx);
            if (g_fxSlots[s].active) rel = g_fxSlots[s].relPath;
        }
        if (rel.empty()) {
            sendHttpResp(client, "404 Not Found", "text/plain", "");
        } else {
            std::ifstream f(resolvePath(rel), std::ios::binary);
            if (f.good()) {
                std::ostringstream ss; ss << f.rdbuf();
                sendHttpResp(client, "200 OK", "image/png", ss.str());
            } else {
                sendHttpResp(client, "404 Not Found", "text/plain", "");
            }
        }
    } else if (method == "POST" && path == "/api/fx/open-folder") {
        namespace fs = std::filesystem;
        std::error_code ec;
        std::string dir = resolvePath("assets/fx");
        fs::create_directories(fs::path(dir), ec);
        ShellExecuteA(nullptr, "open", dir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        sendHttpResp(client, "200 OK", "application/json", "{\"ok\":true}");
    } else if (method == "POST" && path == "/api/seats/open-folder") {
        namespace fs = std::filesystem;
        std::error_code ec;
        std::string dir = resolvePath("assets/seats");
        fs::create_directories(fs::path(dir), ec);
        ShellExecuteA(nullptr, "open", dir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        sendHttpResp(client, "200 OK", "application/json", "{\"ok\":true}");
    } else if (method == "POST" && path == "/api/seats/upload") {
        namespace fs = std::filesystem;
        std::string name = sanitizeAvatarId(getQueryParam(fullPath, "name"));
        std::string role = getQueryParam(fullPath, "role");
        bool reset = (getQueryParam(fullPath, "reset") == "1");
        bool validRole = (role == "single" || role == "bg" || role == "front" || role == "arm");
        if (name.empty() || name == "none" || !validRole || reqBody.empty()) {
            sendHttpResp(client, "400 Bad Request", "application/json", "{\"ok\":false,\"msg\":\"Invalid seat name or layer role\"}");
        } else {
            std::error_code ec;
            fs::path seatsRoot(resolvePath("assets/seats"));
            fs::create_directories(seatsRoot, ec);
            fs::path seatDir = seatsRoot / name;
            fs::path seatPng = seatsRoot / (name + ".png");
            if (reset) {
                if (fs::exists(seatDir, ec)) fs::remove_all(seatDir, ec);
                if (fs::exists(seatPng, ec)) fs::remove(seatPng, ec);
            }
            fs::path targetPath;
            if (role == "single") {
                targetPath = seatPng;
            } else {
                fs::create_directories(seatDir, ec);
                targetPath = seatDir / (role + ".png");
            }
            std::ofstream out(targetPath, std::ios::binary | std::ios::trunc);
            if (out.good()) {
                out.write(reqBody.data(), (std::streamsize)reqBody.size());
                out.close();
                sendHttpResp(client, "200 OK", "application/json",
                             "{\"ok\":true,\"name\":\"" + jsonEscape(name) + "\",\"role\":\"" + jsonEscape(role) + "\"}");
            } else {
                sendHttpResp(client, "500 Internal Server Error", "application/json", "{\"ok\":false,\"msg\":\"Could not write seat PNG\"}");
            }
        }
    } else if (method == "POST" && path == "/api/seats/delete") {
        namespace fs = std::filesystem;
        std::string name;
        extractJsonString(reqBody, "name", name);
        name = sanitizeSeatName(name);
        if (name.empty() || name == "none" || name == "velvet_bench") {
            sendHttpResp(client, "400 Bad Request", "application/json", "{\"ok\":false,\"msg\":\"Cannot delete built-in seat\"}");
        } else {
            std::error_code ec;
            fs::path pDir(resolvePath("assets/seats/" + name));
            fs::path pPng(resolvePath("assets/seats/" + name + ".png"));
            bool removed = false;
            if (fs::exists(pDir, ec) && fs::is_directory(pDir, ec)) { fs::remove_all(pDir, ec); removed = !ec; }
            else if (fs::exists(pPng, ec) && fs::is_regular_file(pPng, ec)) { fs::remove(pPng, ec); removed = !ec; }
            if (removed) {
                bool wasActive = false;
                {
                    std::lock_guard<std::mutex> lk(g_rigMtx);
                    if (g_rig.seat == name) { g_rig.seat = "none"; wasActive = true; }
                }
                if (wasActive) g_needSeatReload.store(true);
                sendHttpResp(client, "200 OK", "application/json", "{\"ok\":true}");
            } else {
                sendHttpResp(client, "404 Not Found", "application/json", "{\"ok\":false,\"msg\":\"Seat not found\"}");
            }
        }
    } else if (method == "POST" && path == "/api/fx/delete") {
        namespace fs = std::filesystem;
        std::string pack;
        extractJsonString(reqBody, "pack", pack);
        pack = sanitizeSeatName(pack);
        if (pack.empty() || pack == "none") {
            sendHttpResp(client, "400 Bad Request", "application/json", "{\"ok\":false,\"msg\":\"Invalid FX pack\"}");
        } else {
            std::error_code ec;
            fs::path pDir(resolvePath("assets/fx/" + pack));
            fs::path pPng(resolvePath("assets/fx/" + pack + ".png"));
            bool removed = false;
            if (fs::exists(pDir, ec) && fs::is_directory(pDir, ec)) { fs::remove_all(pDir, ec); removed = !ec; }
            else if (fs::exists(pPng, ec) && fs::is_regular_file(pPng, ec)) { fs::remove(pPng, ec); removed = !ec; }
            if (removed) {
                bool wasActive = false;
                {
                    std::lock_guard<std::mutex> lk(g_rigMtx);
                    if (g_rig.tentacleColor == pack) { g_rig.tentacleColor = "green"; wasActive = true; }
                }
                if (wasActive) g_needTentacleReload.store(true);
                sendHttpResp(client, "200 OK", "application/json", "{\"ok\":true}");
            } else {
                sendHttpResp(client, "404 Not Found", "application/json", "{\"ok\":false,\"msg\":\"Only custom FX packs in assets/fx/ can be deleted\"}");
            }
        }
    } else if (method == "POST" && path == "/api/fx/upload") {
        namespace fs = std::filesystem;
        std::string pack = sanitizeAvatarId(getQueryParam(fullPath, "pack"));
        std::string idxStr = getQueryParam(fullPath, "idx");
        int idx = std::atoi(idxStr.c_str());
        if (pack.empty() || idx < 0 || idx > 4 || reqBody.empty()) {
            sendHttpResp(client, "400 Bad Request", "application/json", "{\"ok\":false,\"msg\":\"Invalid FX pack name or slot\"}");
        } else {
            std::error_code ec;
            fs::path packDir(resolvePath("assets/fx/" + pack));
            if (idx == 0 && fs::exists(packDir, ec) && fs::is_directory(packDir, ec)) {
                fs::remove_all(packDir, ec);
            }
            fs::create_directories(packDir, ec);
            fs::path targetPath = packDir / ("fx_" + std::to_string(idx) + ".png");
            std::ofstream out(targetPath, std::ios::binary | std::ios::trunc);
            if (out.good()) {
                out.write(reqBody.data(), (std::streamsize)reqBody.size());
                out.close();
                sendHttpResp(client, "200 OK", "application/json",
                             "{\"ok\":true,\"pack\":\"" + jsonEscape(pack) + "\",\"idx\":" + std::to_string(idx) + "}");
            } else {
                sendHttpResp(client, "500 Internal Server Error", "application/json", "{\"ok\":false,\"msg\":\"Could not write FX file\"}");
            }
        }
    } else if (method == "GET" && path == "/api/status") {
        std::string dev, curAv;
        float lvl = 0.0f;
        { std::lock_guard<std::mutex> lk(g_audioMtx); dev = g_audio.deviceName; lvl = g_audio.level; }
        { std::lock_guard<std::mutex> lk(g_rigMtx); curAv = g_activeAvatar; }
        bool trkLive = false;
        float trkFps = 0.0f, trkYaw = 0.0f, trkPitch = 0.0f, trkRoll = 0.0f;
        {
            std::lock_guard<std::mutex> lk(g_trackMtx);
            trkLive = g_track.connected && (nowSeconds() - g_track.lastPacketTime) < 1.5;
            if (trkLive) {
                trkFps = g_track.trackerFps;
                trkYaw = g_track.yaw;
                trkPitch = g_track.pitch;
                trkRoll = g_track.roll;
            }
        }
        std::ostringstream js;
        js << "{\"audio_level\":" << lvl
           << ",\"ram_mb\":" << getProcessRamMB()
           << ",\"device_name\":\"" << jsonEscape(dev) << "\""
           << ",\"active_avatar\":\"" << jsonEscape(curAv) << "\""
           << ",\"tracker_live\":" << (trkLive ? "true" : "false")
           << ",\"tracker_fps\":" << trkFps
           << ",\"tracker_yaw\":" << trkYaw
           << ",\"tracker_pitch\":" << trkPitch
           << ",\"tracker_roll\":" << trkRoll
           << "}";
        sendHttpResp(client, "200 OK", "application/json", js.str());
    } else if (method == "POST" && path == "/api/config") {
        applyConfigJson(reqBody);
        sendHttpResp(client, "200 OK", "application/json", "{\"ok\":true}");
    } else if (method == "POST" && path == "/api/save") {
        bool ok = saveRigConfig(getActiveRigCfgRel());
        sendHttpResp(client, ok ? "200 OK" : "500 Internal Server Error",
                     "application/json", ok ? "{\"ok\":true}" : "{\"ok\":false}");
    } else if (method == "POST" && path == "/api/reload") {
        g_needReload.store(true);
        sendHttpResp(client, "200 OK", "application/json", "{\"ok\":true}");
    } else if (method == "POST" && path == "/api/recenter") {
        g_needRecenter.store(true);
        sendHttpResp(client, "200 OK", "application/json", "{\"ok\":true}");
    } else if (method == "POST" && path == "/api/adb-connect") {
        auto res = runAdbReverse();
        std::ostringstream js;
        js << "{\"ok\":" << (res.first ? "true" : "false")
           << ",\"msg\":\"" << jsonEscape(res.second) << "\"}";
        sendHttpResp(client, "200 OK", "application/json", js.str());
    } else if (method == "GET" && path == "/api/update") {
        sendHttpResp(client, "200 OK", "application/json", buildUpdateJson());
    } else if (method == "POST" && path == "/api/update/config") {
        std::string rawRepo;
        extractJsonString(reqBody, "repo", rawRepo);
        std::string clean = sanitizeRepo(rawRepo);
        bool cleared = true;
        for (char c : rawRepo) if (c != ' ' && c != '\t' && c != '\r' && c != '\n') { cleared = false; break; }
        if (!cleared && clean.empty()) {
            sendHttpResp(client, "400 Bad Request", "application/json",
                         "{\"ok\":false,\"msg\":\"Enter a valid GitHub repo like owner/LiteVTuber\"}");
        } else {
            {
                std::lock_guard<std::mutex> lk(g_updMtx);
                g_upd.repo = clean;
                g_upd.latestVersion.clear();
                g_upd.downloadUrl.clear();
                g_upd.releaseUrl.clear();
                g_upd.notes.clear();
                g_upd.progressPct = 0;
                g_upd.status = clean.empty() ? "unconfigured" : "idle";
                g_upd.message = clean.empty() ? "Auto-update repository cleared." : ("Saved update repo: " + clean);
            }
            saveAppConfig();
            sendHttpResp(client, "200 OK", "application/json", buildUpdateJson());
        }
    } else if (method == "POST" && path == "/api/update/check") {
        startUpdateCheckAsync(false);
        sendHttpResp(client, "200 OK", "application/json", buildUpdateJson());
    } else if (method == "POST" && path == "/api/update/install") {
        startUpdateInstallAsync();
        sendHttpResp(client, "200 OK", "application/json", buildUpdateJson());
    } else if (method == "GET" && path == "/favicon.ico") {
        std::ifstream icoFile(resolvePath("assets/litevtuber.ico"), std::ios::binary);
        if (icoFile.good()) {
            std::ostringstream ss; ss << icoFile.rdbuf();
            sendHttpResp(client, "200 OK", "image/x-icon", ss.str());
        } else {
            sendHttpResp(client, "404 Not Found", "text/plain", "");
        }
    } else if (method == "GET" && path == "/logo.png") {
        std::ifstream pngFile(resolvePath("assets/logo.png"), std::ios::binary);
        if (pngFile.good()) {
            std::ostringstream ss; ss << pngFile.rdbuf();
            sendHttpResp(client, "200 OK", "image/png", ss.str());
        } else {
            sendHttpResp(client, "404 Not Found", "text/plain", "");
        }
    } else if (method == "GET" && (path == "/config" || path == "/config/")) {
        std::ifstream htmlFile(resolvePath("web/config.html"), std::ios::binary);
        std::string body = "<html><body><h2>web/config.html not found</h2></body></html>";
        if (htmlFile.good()) { std::ostringstream ss; ss << htmlFile.rdbuf(); body = ss.str(); }
        sendHttpResp(client, "200 OK", "text/html; charset=utf-8", body);
    } else {
        // Default: serve web/tracker.html on GET /
        std::ifstream htmlFile(resolvePath("web/tracker.html"), std::ios::binary);
        std::string body = "<html><body><h2>LiteVTuber: web/tracker.html not found</h2></body></html>";
        if (htmlFile.good()) { std::ostringstream ss; ss << htmlFile.rdbuf(); body = ss.str(); }
        sendHttpResp(client, "200 OK", "text/html; charset=utf-8", body);
    }
    closesocket(client);
}

static void serverThreadProc() {
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return;

    SOCKET listenSock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (listenSock == INVALID_SOCKET) { WSACleanup(); return; }

    int reuse = 1;
    setsockopt(listenSock, SOL_SOCKET, SO_REUSEADDR, (const char*)&reuse, sizeof(reuse));

    sockaddr_in addr = {};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(8765);

    if (bind(listenSock, (sockaddr*)&addr, sizeof(addr)) == SOCKET_ERROR ||
        listen(listenSock, 8) == SOCKET_ERROR) {
        closesocket(listenSock);
        WSACleanup();
        return;
    }

    u_long nb = 1;
    ioctlsocket(listenSock, FIONBIO, &nb);

    while (g_running.load()) {
        SOCKET c = accept(listenSock, nullptr, nullptr);
        if (c != INVALID_SOCKET) {
            u_long blk = 0;
            ioctlsocket(c, FIONBIO, &blk);
            std::thread(handleClient, c).detach();
        } else {
            Sleep(25);
        }
    }

    closesocket(listenSock);
    WSACleanup();
}

// ============================================================================
// Avatar Texture Loading (GDI+ -> OpenGL RGBA8, Zero External Dependencies)
// ============================================================================

struct AvatarTexture {
    GLuint id = 0;
    int width = 534;
    int height = 577;
    float u0 = 0.0f, v0 = 0.0f, u1 = 1.0f, v1 = 1.0f;
    float visTopFrac = 0.0f;
};

struct SpritePack {
    AvatarTexture chairBg;
    AvatarTexture chairSeat;
    AvatarTexture chairArm;
    AvatarTexture backHair;
    AvatarTexture neckFiller;
    AvatarTexture bodyLayer;
    AvatarTexture headLayer;
    AvatarTexture armL;
    AvatarTexture propsOverlay;
    AvatarTexture eyebrows;
    AvatarTexture glasses;
    AvatarTexture bangs;
    AvatarTexture blush;
    // Eyes: 0=open, 1=happy, 2=smug, 3=closed
    AvatarTexture eyeL[4];
    AvatarTexture eyeR[4];
    // Mouths: 0=closed, 1=small, 2=ah, 3=oh, 4=cat, 5=blep, 6=wide(fanged), 7=smile, 8=eh(half-open), 9=ee(stretched teeth), 10=fv(teeth on lower lip)
    AvatarTexture mouth[11];
    // Background animated neon tentacles
    AvatarTexture tentacle[5];
    bool hasSprites = false;
    bool hasEyeSprites = false;
    bool hasMouthSprites = false;
    bool hasRigidLayers = false;
    bool hasTentacles = false;
};

static SpritePack g_sprites;

static bool loadAvatarTexture(const std::string& path, AvatarTexture& tex, bool trimTransparent = false) {
    std::string full = resolvePath(path);
    int wlen = MultiByteToWideChar(CP_UTF8, 0, full.c_str(), -1, nullptr, 0);
    std::wstring wpath(wlen, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, full.c_str(), -1, &wpath[0], wlen);

    Gdiplus::Bitmap bmp(wpath.c_str());
    if (bmp.GetLastStatus() != Gdiplus::Ok) return false;

    int w = (int)bmp.GetWidth();
    int h = (int)bmp.GetHeight();
    Gdiplus::Rect rect(0, 0, w, h);
    Gdiplus::BitmapData bd;
    if (bmp.LockBits(&rect, Gdiplus::ImageLockModeRead, PixelFormat32bppARGB, &bd) != Gdiplus::Ok)
        return false;

    int minX = 0, minY = 0, maxX = w - 1, maxY = h - 1;
    if (trimTransparent && w > 8 && h > 8) {
        minX = w; minY = h; maxX = -1; maxY = -1;
        for (int y = 0; y < h; ++y) {
            const uint8_t* src = (const uint8_t*)bd.Scan0 + y * bd.Stride;
            for (int x = 0; x < w; ++x) {
                if (src[x * 4 + 3] >= 4) {
                    if (x < minX) minX = x;
                    if (x > maxX) maxX = x;
                    if (y < minY) minY = y;
                    if (y > maxY) maxY = y;
                }
            }
        }
        if (maxX < minX || maxY < minY) {
            minX = 0; minY = 0; maxX = 0; maxY = 0;
        } else {
            // Keep a 2px transparent pad inside the full canvas so GL_LINEAR edges stay cleanly feathered
            minX = std::max(0, minX - 2);
            minY = std::max(0, minY - 2);
            maxX = std::min(w - 1, maxX + 2);
            maxY = std::min(h - 1, maxY + 2);
        }
    }

    int cw = maxX - minX + 1;
    int ch = maxY - minY + 1;
    int visMinY = h;
    std::vector<uint8_t> rgba((size_t)cw * ch * 4);
    for (int y = 0; y < ch; ++y) {
        const uint8_t* src = (const uint8_t*)bd.Scan0 + (minY + y) * bd.Stride + minX * 4;
        uint8_t* dst = &rgba[(size_t)y * cw * 4];
        for (int x = 0; x < cw; ++x) {
            // GDI+ ARGB in little-endian memory is B, G, R, A -> upload as Premultiplied RGBA
            // Zero ultra-faint alpha noise (<4) so empty PNG margins never leave faint box halos
            uint8_t a = src[x * 4 + 3];
            if (a >= 10 && (minY + y) < visMinY) visMinY = minY + y;
            if (a < 4) a = 0;
            dst[x * 4 + 0] = (uint8_t)((src[x * 4 + 2] * (uint32_t)a + 127) / 255);
            dst[x * 4 + 1] = (uint8_t)((src[x * 4 + 1] * (uint32_t)a + 127) / 255);
            dst[x * 4 + 2] = (uint8_t)((src[x * 4 + 0] * (uint32_t)a + 127) / 255);
            dst[x * 4 + 3] = a;
        }
    }
    bmp.UnlockBits(&bd);

    if (tex.id == 0) glGenTextures(1, &tex.id);
    glBindTexture(GL_TEXTURE_2D, tex.id);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, cw, ch, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());

    tex.width = w;
    tex.height = h;
    tex.u0 = (float)minX / (float)std::max(1, w);
    tex.v0 = (float)minY / (float)std::max(1, h);
    tex.u1 = (float)(maxX + 1) / (float)std::max(1, w);
    tex.v1 = (float)(maxY + 1) / (float)std::max(1, h);
    tex.visTopFrac = (visMinY < h) ? ((float)visMinY / (float)std::max(1, h)) : 0.0f;
    return true;
}

static void loadSeatTextures(SpritePack& sp, const std::string& seatName) {
    auto del = [](AvatarTexture& t) { if (t.id) { glDeleteTextures(1, &t.id); t.id = 0; } };
    del(sp.chairBg); del(sp.chairSeat); del(sp.chairArm);

    std::string clean = sanitizeSeatName(seatName);
    if (clean == "none") return;

    namespace fs = std::filesystem;
    std::error_code ec;
    std::string dirRel = "assets/seats/" + clean;
    if (fs::exists(resolvePath(dirRel), ec) && fs::is_directory(resolvePath(dirRel), ec)) {
        if (!loadAvatarTexture(dirRel + "/bg.png", sp.chairBg, true))
            loadAvatarTexture(dirRel + "/chair_bg.png", sp.chairBg, true);
        if (!loadAvatarTexture(dirRel + "/front.png", sp.chairSeat, true))
            loadAvatarTexture(dirRel + "/chair_seat.png", sp.chairSeat, true);
        if (!loadAvatarTexture(dirRel + "/arm.png", sp.chairArm, true))
            loadAvatarTexture(dirRel + "/chair_arm.png", sp.chairArm, true);
        return;
    }
    std::string singleRel = "assets/seats/" + clean + ".png";
    if (fs::exists(resolvePath(singleRel), ec)) {
        loadAvatarTexture(singleRel, sp.chairBg, true);
        return;
    }
    // Fallback to legacy assets/sprites/chair_*.png
    loadAvatarTexture("assets/sprites/chair_bg.png", sp.chairBg, true);
    loadAvatarTexture("assets/sprites/chair_seat.png", sp.chairSeat, true);
    loadAvatarTexture("assets/sprites/chair_arm.png", sp.chairArm, true);
}

static void loadTentacleTextures(SpritePack& sp, const std::string& packName, bool uploadGpu = true) {
    auto del = [](AvatarTexture& t) { if (t.id) { glDeleteTextures(1, &t.id); t.id = 0; } };
    for (int i = 0; i < 5; ++i) del(sp.tentacle[i]);

    std::string clean = sanitizeSeatName(packName);
    if (clean == "none") clean = "green";

    namespace fs = std::filesystem;
    std::error_code ec;
    std::string loadedRel[5];
    std::string loadedName[5];

    auto tryLoadTex = [&](const std::string& rel, int idx) -> bool {
        if (!fs::exists(resolvePath(rel), ec)) return false;
        if (!uploadGpu || loadAvatarTexture(rel, sp.tentacle[idx])) {
            loadedRel[idx] = rel;
            loadedName[idx] = fs::path(rel).filename().string();
            return true;
        }
        return false;
    };

    auto loadFromDir = [&](const std::string& dirRel) -> bool {
        fs::path dir(resolvePath(dirRel));
        if (!fs::exists(dir, ec) || !fs::is_directory(dir, ec)) return false;
        bool loadedNamed = false;
        for (int i = 0; i < 5; ++i) {
            std::string si = std::to_string(i);
            if (tryLoadTex(dirRel + "/fx_" + si + ".png", i) ||
                tryLoadTex(dirRel + "/prop_" + si + ".png", i) ||
                tryLoadTex(dirRel + "/tentacle_" + si + ".png", i)) {
                loadedNamed = true;
            }
        }
        if (loadedNamed) return true;
        // Generic folder: load any 1..5 PNGs alphabetically (e.g. wings, flames, ribbons, tails)
        std::vector<std::string> pngs;
        for (const auto& entry : fs::directory_iterator(dir, ec)) {
            if (!entry.is_regular_file(ec)) continue;
            std::string ext = entry.path().extension().string();
            std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c){ return (char)std::tolower(c); });
            if (ext == ".png") pngs.push_back(entry.path().filename().string());
        }
        std::sort(pngs.begin(), pngs.end());
        bool any = false;
        for (size_t i = 0; i < pngs.size() && i < 5; ++i) {
            any |= tryLoadTex(dirRel + "/" + pngs[i], (int)i);
        }
        return any;
    };

    bool isCustomFx = false;
    bool anyFx = loadFromDir("assets/fx/" + clean);
    if (anyFx) isCustomFx = true;
    if (!anyFx) {
        std::string singleRel = "assets/fx/" + clean + ".png";
        if (fs::exists(resolvePath(singleRel), ec)) {
            anyFx = tryLoadTex(singleRel, 0);
            if (anyFx) isCustomFx = true;
        }
    }
    if (!anyFx) anyFx = loadFromDir("assets/tentacles/" + clean);
    if (!anyFx) anyFx = loadFromDir("assets/tentacles/green");
    if (!anyFx) {
        for (int i = 0; i < 5; ++i) {
            anyFx |= tryLoadTex("assets/sprites/tentacle_" + std::to_string(i) + ".png", i);
        }
    }
    sp.hasTentacles = anyFx && uploadGpu;

    // Build exact per-slot mapping & thumbnail metadata:
    //  - Built-in tentacles keep classic {0, 0(flip), 4, 1, 3} arrangement.
    //  - Custom FX packs: 1 PNG auto-mirrors onto slots #1 & #2; 2..5 PNGs map directly 1-to-1 to slots #1..#5!
    FxSlotMeta nextSlots[5];
    if (anyFx) {
        if (!isCustomFx) {
            const int mapIdx[5]   = {0, 0, 4, 1, 3};
            const bool mapFlip[5] = {false, true, false, false, true};
            for (int s = 0; s < 5; ++s) {
                int ti = mapIdx[s];
                if (!loadedRel[ti].empty()) {
                    nextSlots[s] = {true, ti, mapFlip[s], loadedRel[ti], loadedName[ti]};
                }
            }
        } else {
            int count = 0;
            for (int i = 0; i < 5; ++i) if (!loadedRel[i].empty()) count++;
            if (count == 1) {
                int onlyIdx = 0;
                for (int i = 0; i < 5; ++i) if (!loadedRel[i].empty()) { onlyIdx = i; break; }
                nextSlots[0] = {true, onlyIdx, false, loadedRel[onlyIdx], loadedName[onlyIdx]};
                nextSlots[1] = {true, onlyIdx, true,  loadedRel[onlyIdx], loadedName[onlyIdx] + " (Mirrored)"};
            } else {
                int s = 0;
                for (int i = 0; i < 5 && s < 5; ++i) {
                    if (!loadedRel[i].empty()) {
                        nextSlots[s] = {true, i, false, loadedRel[i], loadedName[i]};
                        s++;
                    }
                }
            }
        }
    }
    {
        std::lock_guard<std::mutex> lk(g_rigMtx);
        for (int s = 0; s < 5; ++s) g_fxSlots[s] = nextSlots[s];
    }
}

static void freeSpritePack(SpritePack& sp) {
    auto del = [](AvatarTexture& t) { if (t.id) { glDeleteTextures(1, &t.id); t.id = 0; } };
    del(sp.chairBg); del(sp.chairSeat); del(sp.chairArm); del(sp.backHair); del(sp.neckFiller);
    del(sp.bodyLayer); del(sp.headLayer); del(sp.armL); del(sp.propsOverlay);
    del(sp.eyebrows); del(sp.glasses); del(sp.bangs); del(sp.blush);
    for (int i = 0; i < 4; ++i) { del(sp.eyeL[i]); del(sp.eyeR[i]); }
    for (int i = 0; i < 11; ++i) { del(sp.mouth[i]); }
    for (int i = 0; i < 5; ++i) { del(sp.tentacle[i]); }
    sp.hasRigidLayers = false;
    sp.hasSprites = false;
    sp.hasEyeSprites = false;
    sp.hasMouthSprites = false;
    sp.hasTentacles = false;
}

static void loadSpritePack(SpritePack& sp) {
    freeSpritePack(sp);
    std::string curSeat, curTentColor, curAv;
    { std::lock_guard<std::mutex> lk(g_rigMtx); curSeat = g_rig.seat; curTentColor = g_rig.tentacleColor; curAv = g_activeAvatar; }
    loadSeatTextures(sp, curSeat);

    std::string spPrefix = getAvatarDirRel(curAv) + "/sprites/";
    // Auto-trim empty transparent canvas margins on all full-canvas layers (pixel-identical via tex.u0..v1, cuts RAM dramatically!)
    loadAvatarTexture(spPrefix + "neck_filler.png", sp.neckFiller, true);
    bool okBody = loadAvatarTexture(spPrefix + "body_layer.png", sp.bodyLayer, true);
    bool okHead = loadAvatarTexture(spPrefix + "head_layer.png", sp.headLayer, true);
    loadAvatarTexture(spPrefix + "back_hair.png", sp.backHair, okBody);
    loadAvatarTexture(spPrefix + "arm_l.png", sp.armL, true);
    loadAvatarTexture(spPrefix + "props_overlay.png", sp.propsOverlay, true);
    sp.hasRigidLayers = okBody || okHead;
    loadAvatarTexture(spPrefix + "eyebrows.png", sp.eyebrows, true);
    loadAvatarTexture(spPrefix + "glasses.png", sp.glasses, true);
    loadAvatarTexture(spPrefix + "bangs.png", sp.bangs, true);
    loadAvatarTexture(spPrefix + "blush.png", sp.blush, false);

    const char* eyeNames[4] = {"open", "happy", "smug", "closed"};
    bool anyEye = false;
    for (int i = 0; i < 4; ++i) {
        anyEye |= loadAvatarTexture(spPrefix + "eye_" + eyeNames[i] + "_l.png", sp.eyeL[i]);
        anyEye |= loadAvatarTexture(spPrefix + "eye_" + eyeNames[i] + "_r.png", sp.eyeR[i]);
    }
    const char* mouthNames[7] = {"closed", "small", "ah", "oh", "cat", "blep", "wide"};
    bool anyMouth = false;
    for (int i = 0; i < 7; ++i) {
        anyMouth |= loadAvatarTexture(spPrefix + "mouth_" + mouthNames[i] + ".png", sp.mouth[i]);
    }
    anyMouth |= loadAvatarTexture(spPrefix + "mouth_smile.png", sp.mouth[7]);
    if (!loadAvatarTexture(spPrefix + "mouth_eh.png", sp.mouth[8])) {
        loadAvatarTexture(spPrefix + "mouth_half.png", sp.mouth[8]);
    }
    anyMouth |= (sp.mouth[8].id != 0);
    anyMouth |= loadAvatarTexture(spPrefix + "mouth_ee.png", sp.mouth[9]);
    if (!loadAvatarTexture(spPrefix + "mouth_fv.png", sp.mouth[10])) {
        if (!loadAvatarTexture(spPrefix + "mouth_f.png", sp.mouth[10])) {
            loadAvatarTexture(spPrefix + "mouth_v.png", sp.mouth[10]);
        }
    }
    anyMouth |= (sp.mouth[10].id != 0);
    sp.hasEyeSprites = anyEye;
    sp.hasMouthSprites = anyMouth;
    sp.hasSprites = anyEye || anyMouth;

    float curTentScale = 0.0f;
    { std::lock_guard<std::mutex> lk(g_rigMtx); curTentScale = g_rig.tentacleScale; }
    bool wantFxGpu = g_showTentacles.load() && (curTentScale > 0.01f);
    loadTentacleTextures(sp, curTentColor, wantFxGpu);
}

// ============================================================================
// 2.5D Avatar Animator (Spring Physics + Mesh Warp + Face Overlays)
// ============================================================================

struct AnimState {
    float yaw = 0.0f, pitch = 0.0f, roll = 0.0f;
    float blinkL = 0.0f, blinkR = 0.0f;
    float gazeX = 0.0f, gazeY = 0.0f;
    float brow = 0.0f, smile = 0.0f;
    float mouthOpen = 0.0f, mouthWidth = 0.5f;

    // Secondary springs
    float bounceY = 0.0f, bounceVel = 0.0f;
    float swayX = 0.0f, swayVelX = 0.0f;
    float swayY = 0.0f, swayVelY = 0.0f;
    float prevYaw = 0.0f, prevPitch = 0.0f, prevRoll = 0.0f;
    float breathPhase = 0.0f;
    float time = 0.0f;

    // Auto-blink state
    float nextBlinkAt = 2.6f;
    float blinkTimer = -1.0f;
    bool doubleBlink = false;

    // Natural non-tracking pose-hold & conversational gesture state
    float autoGoalYaw = 0.0f, autoGoalPitch = 0.0f, autoGoalRoll = 0.0f;
    float autoCurYaw = 0.0f, autoCurPitch = 0.0f, autoCurRoll = 0.0f;
    float autoGoalGazeX = 0.0f, autoGoalGazeY = 0.0f;
    float autoCurGazeX = 0.0f, autoCurGazeY = 0.0f;
    float autoNextPoseAt = 2.2f;
    float autoTalkTiltDir = 1.0f;
    float autoTalkAccent = 0.0f;
    bool  autoWasTalking = false;

    // Debounced audio lip-sync state machine + smooth crossfade (prevents rapid sprite chatter!)
    int   mouthState = 0;         // 0=closed, 8=eh(half-open), 2=ah, 3=oh, 9=ee, 10=fv, 6=wide(chaos)
    int   prevMouthState = 0;
    float mouthBlend = 1.0f;      // 0..1 smooth 45ms crossfade from prevMouthState -> mouthState
    float mouthHoldTimer = 0.0f;

    // Smooth tracker crossfade & held-wink state
    float trackBlend = 0.0f;
    float winkHoldL = 0.0f;
    float winkHoldR = 0.0f;
    bool winkActiveL = false;
    bool winkActiveR = false;

    // Particles
    std::vector<Particle> particles;
    float particleSpawnAcc = 0.0f;
};

struct Vec2 { float x, y; };

// Evaluate displaced normalized position (0..1, 0..1) for any UV on the avatar
static Vec2 deformUV(float u, float v, const AnimState& a, const RigConfig& r) {
    float x = u;
    float y = v;

    // 1. Breathing (anchored near bottom, expands chest gently)
    float breath = std::sin(a.breathPhase);
    float chestDist = std::hypot((u - r.breathX) * 1.4f, (v - r.breathY) * 1.8f);
    float wChest = smoothstep(0.65f, 0.05f, chestDist);
    float anchorBottom = smoothstep(1.02f, 0.72f, v);
    y -= breath * 0.008f * anchorBottom;
    x += (u - r.breathX) * breath * 0.015f * wChest;
    y += (v - r.breathY) * breath * 0.012f * wChest;

    // 2. Voice-reactive squash & stretch bounce (bottom stays rooted!)
    float bounceAmt = a.bounceY;
    float rootW = smoothstep(1.02f, 0.25f, v);
    y -= bounceAmt * 0.042f * rootW;
    x += (u - 0.55f) * (-bounceAmt * 0.028f) * smoothstep(0.95f, 0.35f, v);

    // 3. Head rotation (roll) + 2.5D yaw/pitch parallax around neck pivot
    float hx = (u - r.headCenterX) / r.headRadiusX;
    float hy = (v - r.headCenterY) / r.headRadiusY;
    float hDist = std::sqrt(hx * hx + hy * hy);
    float wHead = smoothstep(1.48f, 0.42f, hDist);
    // Inner face shifts slightly more than outer hair/horns -> true 2.5D depth feel!
    float wFace = smoothstep(0.88f, 0.18f, hDist);

    // Roll rotation around neck pivot
    float ang = a.roll * 0.22f * wHead;
    float cs = std::cos(ang), sn = std::sin(ang);
    float dx = x - r.headPivotX;
    float dy = y - r.headPivotY;
    x = r.headPivotX + dx * cs - dy * sn;
    y = r.headPivotY + dx * sn + dy * cs;

    // 2.5D Yaw & Pitch shift (face leads, outer head follows)
    float yawShift = a.yaw * (0.022f * wHead + 0.024f * wFace);
    float pitchShift = -a.pitch * (0.018f * wHead + 0.020f * wFace);
    x += yawShift;
    y += pitchShift;

    // Subtle 2.5D foreshortening on yaw
    x += (u - r.headCenterX) * (-std::fabs(a.yaw) * 0.04f * wHead);

    // 4. Secondary Spring Physics: Hair, Horns/Hat, Cross Earring & Props (Turkey Leg / Pie)
    // Left side (turkey leg + left flowing hair)
    float wLeftProp = smoothstep(0.47f, 0.18f, u) * smoothstep(0.95f, 0.30f, v);
    float leftWave = std::sin(a.time * 2.4f + v * 5.0f) * 0.0045f;
    x += (a.swayX * 0.032f + leftWave) * wLeftProp;
    y += (a.swayY * 0.028f + std::cos(a.time * 2.1f + u * 4.0f) * 0.005f) * wLeftProp;

    // Right side (pumpkin pie + right hair + earring)
    float wRightProp = smoothstep(0.68f, 0.88f, u) * smoothstep(0.95f, 0.25f, v);
    float rightWave = std::sin(a.time * 2.6f + v * 5.5f + 1.3f) * 0.0045f;
    x += (a.swayX * 0.030f + rightWave) * wRightProp;
    y += (-a.swayY * 0.024f + std::sin(a.time * 2.2f + 0.9f) * 0.005f) * wRightProp;

    // Top horns / hat gentle follow-through
    float wTop = smoothstep(0.36f, 0.12f, v) * smoothstep(0.12f, 0.35f, u) * smoothstep(0.90f, 0.65f, u);
    x += a.swayX * 0.026f * wTop;
    y += a.swayY * 0.016f * wTop;

    // Hanging mid-lower hair wave
    float wHairTips = smoothstep(0.45f, 0.72f, v) * smoothstep(0.98f, 0.75f, v) * (1.0f - wFace);
    x += std::sin(a.time * 2.9f + v * 7.0f + u * 3.0f) * 0.0042f * wHairTips + a.swayX * 0.018f * wHairTips;

    return {x, y};
}

static void updateAnim(AnimState& a, float dt, const AudioState& aud, const TrackerState& trk, const RigConfig& r, double nowT) {
    a.time += dt;
    float breathSpeed = (g_mood == 4) ? 1.15f : ((g_mood == 3) ? 2.4f : 1.75f);
    a.breathPhase += dt * breathSpeed;

    bool trkAlive = trk.connected && (nowT - trk.lastPacketTime) < 1.5;
    float targetBlend = trkAlive ? 1.0f : 0.0f;
    a.trackBlend += (targetBlend - a.trackBlend) * std::min(1.0f, dt * 6.0f);

    // Natural non-tracking Auto-Anim: realistic pose holds, soft glances, gentle breathing,
    // and subtle phrase-level conversational nods/tilts instead of constant sine-wave metronomes!
    float moodEnergy = (g_mood == 3) ? 1.35f : ((g_mood == 4) ? 0.60f : 1.0f);
    auto randUnit = []() -> float { return ((float)(rand() % 2001) / 1000.0f) - 1.0f; }; // -1..+1

    if (a.time >= a.autoNextPoseAt) {
        // 55% of the time stay comfortably centered toward the viewer/camera; 45% gentle glance/tilt
        bool glance = (rand() % 100) < 45;
        if (glance) {
            a.autoGoalYaw   = randUnit() * 0.34f * moodEnergy;
            a.autoGoalPitch = randUnit() * 0.14f * moodEnergy;
            a.autoGoalRoll  = randUnit() * 0.22f * moodEnergy;
            a.autoGoalGazeX = clampf(a.autoGoalYaw * 1.1f + randUnit() * 0.15f, -0.55f, 0.55f);
            a.autoGoalGazeY = clampf(a.autoGoalPitch * 0.8f + randUnit() * 0.12f, -0.35f, 0.35f);
        } else {
            a.autoGoalYaw   = randUnit() * 0.09f * moodEnergy;
            a.autoGoalPitch = randUnit() * 0.06f * moodEnergy;
            a.autoGoalRoll  = randUnit() * 0.08f * moodEnergy;
            a.autoGoalGazeX = randUnit() * 0.14f;
            a.autoGoalGazeY = randUnit() * 0.08f;
        }
        float minHold = (g_mood == 3) ? 1.6f : ((g_mood == 4) ? 3.2f : 2.3f);
        float spanHold = (g_mood == 3) ? 1.8f : ((g_mood == 4) ? 3.0f : 2.8f);
        a.autoNextPoseAt = a.time + minHold + ((float)(rand() % 1000) / 1000.0f) * spanHold;
    }

    // Subtle conversational phrase emphasis (picks one gentle tilt direction per spoken phrase, no per-syllable jitter!)
    bool isTalkingNow = (aud.level > 0.13f);
    if (isTalkingNow && !a.autoWasTalking) {
        a.autoTalkTiltDir = ((rand() % 2) == 0) ? 1.0f : -1.0f;
        // Gently bring attention back toward center when starting to speak
        a.autoGoalYaw *= 0.45f;
        a.autoGoalGazeX *= 0.4f;
    }
    a.autoWasTalking = isTalkingNow;
    float talkTarget = isTalkingNow ? clampf((aud.level - 0.10f) * 0.9f, 0.0f, 1.0f) : 0.0f;
    a.autoTalkAccent += (talkTarget - a.autoTalkAccent) * std::min(1.0f, dt * (isTalkingNow ? 5.5f : 2.5f));

    // Smooth, organic glide toward current pose goal
    float poseLerp = std::min(1.0f, dt * ((g_mood == 3) ? 3.2f : ((g_mood == 4) ? 1.5f : 2.2f)));
    a.autoCurYaw   += (a.autoGoalYaw   - a.autoCurYaw)   * poseLerp;
    a.autoCurPitch += (a.autoGoalPitch - a.autoCurPitch) * poseLerp;
    a.autoCurRoll  += (a.autoGoalRoll  - a.autoCurRoll)  * poseLerp;
    a.autoCurGazeX += (a.autoGoalGazeX - a.autoCurGazeX) * std::min(1.0f, dt * 4.5f);
    a.autoCurGazeY += (a.autoGoalGazeY - a.autoCurGazeY) * std::min(1.0f, dt * 4.5f);

    // Whisper-soft breathing & micro-drift so holding a pose still feels genuinely alive
    float breathDrift = std::sin(a.breathPhase);
    float microYaw   = std::sin(a.time * 0.37f) * 0.035f + std::sin(a.time * 0.83f + 1.1f) * 0.015f;
    float microPitch = breathDrift * 0.045f + std::sin(a.time * 0.41f + 0.5f) * 0.018f;
    float microRoll  = std::sin(a.time * 0.29f + 0.7f) * 0.040f;

    float talkNod   = -a.autoTalkAccent * 0.09f * moodEnergy + std::sin(a.time * 2.4f) * a.autoTalkAccent * 0.035f;
    float talkTilt  =  a.autoTalkAccent * 0.11f * a.autoTalkTiltDir * moodEnergy;

    float idleYaw   = clampf(a.autoCurYaw   + microYaw,  -0.55f, 0.55f);
    float idlePitch = clampf(a.autoCurPitch + microPitch + talkNod, -0.35f, 0.35f);
    float idleRoll  = clampf(a.autoCurRoll  + microRoll  + talkTilt, -0.45f, 0.45f);

    // Auto-blink state machine
    float autoBlink = 0.0f;
    if (a.blinkTimer >= 0.0f) {
        a.blinkTimer += dt;
        float dur = 0.145f;
        if (a.blinkTimer < dur * 0.45f) {
            autoBlink = a.blinkTimer / (dur * 0.45f);
        } else if (a.blinkTimer < dur) {
            autoBlink = 1.0f - (a.blinkTimer - dur * 0.45f) / (dur * 0.55f);
        } else {
            if (a.doubleBlink) {
                a.doubleBlink = false;
                a.blinkTimer = 0.0f;
            } else {
                a.blinkTimer = -1.0f;
                a.nextBlinkAt = a.time + 2.3f + (float)(rand() % 3300) / 1000.0f;
            }
        }
    } else if (a.time >= a.nextBlinkAt) {
        a.blinkTimer = 0.0f;
        a.doubleBlink = (rand() % 5 == 0);
    }

    float idleGazeX = a.autoCurGazeX;
    float idleGazeY = a.autoCurGazeY;

    // Blend procedural idle with real Android phone tracking
    float b = a.trackBlend;
    float targetYaw   = idleYaw   * (1.0f - b) + trk.yaw   * b;
    float targetPitch = idlePitch * (1.0f - b) + trk.pitch * b;
    float targetRoll  = idleRoll  * (1.0f - b) + trk.roll  * b;
    float targetBL    = autoBlink * (1.0f - b) + trk.blinkL * b;
    float targetBR    = autoBlink * (1.0f - b) + trk.blinkR * b;
    float targetGX    = idleGazeX * (1.0f - b) + trk.gazeX * b;
    float targetGY    = idleGazeY * (1.0f - b) + trk.gazeY * b;

    // Expression mood modifiers
    if (g_mood == 4) { // Cozy / Sleepy half-lids
        targetBL = std::max(targetBL, 0.48f);
        targetBR = std::max(targetBR, 0.48f);
    } else if (g_mood == 5) { // Chaos smug narrow lids
        targetBL = std::max(targetBL, 0.28f);
        targetBR = std::max(targetBR, 0.28f);
    }

    float smoothPose = std::min(1.0f, dt * 16.0f);
    a.yaw   += (targetYaw   - a.yaw)   * smoothPose;
    a.pitch += (targetPitch - a.pitch) * smoothPose;
    a.roll  += (targetRoll  - a.roll)  * smoothPose;
    a.gazeX += (targetGX    - a.gazeX) * std::min(1.0f, dt * 14.0f);
    a.gazeY += (targetGY    - a.gazeY) * std::min(1.0f, dt * 14.0f);
    a.blinkL += (targetBL - a.blinkL) * std::min(1.0f, dt * 28.0f);
    a.blinkR += (targetBR - a.blinkR) * std::min(1.0f, dt * 28.0f);

    // Held-wink detector: requires deliberately holding one eye closed (~0.22s) while the other stays open,
    // so quick natural blinks (even with 1-2 frame L/R camera lag) NEVER flash as accidental winks!
    float ws = clampf(r.winkSens, 0.0f, 1.0f);
    float closeTh = clampf(r.blinkThresh, 0.25f, 0.90f);
    if (trkAlive && ws > 0.05f) {
        float winkDelta    = 0.34f - ws * 0.22f;              // ~0.20 at default 0.65
        float winkMinClose = closeTh * (0.95f - ws * 0.45f);  // ~0.38 at default 0.65
        float winkHoldSec  = 0.30f - ws * 0.12f;              // ~0.22s hold at default 0.65
        float relDelta     = winkDelta * 0.65f;               // Hysteresis so held wink doesn't flicker
        float relMinClose  = winkMinClose * 0.80f;

        bool bothClosed = (a.blinkL >= closeTh * 0.88f) && (a.blinkR >= closeTh * 0.88f);
        bool rawL = !bothClosed && (a.blinkL >= (a.winkActiveL ? relMinClose : winkMinClose))
                 && ((a.blinkL - a.blinkR) >= (a.winkActiveL ? relDelta : winkDelta));
        bool rawR = !bothClosed && (a.blinkR >= (a.winkActiveR ? relMinClose : winkMinClose))
                 && ((a.blinkR - a.blinkL) >= (a.winkActiveR ? relDelta : winkDelta));

        if (rawL && !rawR) {
            a.winkHoldL = std::min(1.0f, a.winkHoldL + dt);
            a.winkHoldR = 0.0f;
            a.winkActiveR = false;
            if (a.winkHoldL >= winkHoldSec) a.winkActiveL = true;
        } else if (rawR && !rawL) {
            a.winkHoldR = std::min(1.0f, a.winkHoldR + dt);
            a.winkHoldL = 0.0f;
            a.winkActiveL = false;
            if (a.winkHoldR >= winkHoldSec) a.winkActiveR = true;
        } else {
            a.winkHoldL = 0.0f;
            a.winkHoldR = 0.0f;
            a.winkActiveL = false;
            a.winkActiveR = false;
        }
    } else {
        a.winkHoldL = a.winkHoldR = 0.0f;
        a.winkActiveL = a.winkActiveR = false;
    }
    // Eyebrows: track live camera brow raises directly when face tracking is active;
    // in non-tracking mode, keep brows relaxed during normal talking and only gently lift on loud emphasis!
    float targetBrow = trkAlive
        ? clampf(trk.brow, 0.0f, 1.0f)
        : clampf((aud.level - 0.50f) * 0.72f, 0.0f, 0.36f);
    float browLerp = trkAlive ? smoothPose : std::min(1.0f, dt * 4.5f);
    a.brow += (targetBrow - a.brow) * browLerp;
    float moodSmile = (g_mood == 2) ? 0.85f : ((g_mood == 5) ? 0.5f : 0.0f);
    float targetSmile = std::max(moodSmile, trkAlive ? trk.smile : 0.0f);
    a.smile += (targetSmile - a.smile) * smoothPose;

    // Lip-sync: PC audio is ALWAYS primary (<10 ms sync!), blended nicely with phone jaw if talking
    float audioMouth = aud.level;
    float phoneJaw = trkAlive ? clampf((trk.jaw - 0.06f) * 1.45f, 0.0f, 1.0f) : 0.0f;
    float targetMouth = std::max(audioMouth, phoneJaw * 0.72f);
    if (g_manualPulse > 0.0f) {
        targetMouth = std::max(targetMouth, g_manualPulse);
        g_manualPulse = std::max(0.0f, g_manualPulse - dt * 2.5f);
    }
    a.mouthOpen += (targetMouth - a.mouthOpen) * std::min(1.0f, dt * (targetMouth > a.mouthOpen ? 32.0f : 24.0f));
    a.mouthWidth += (aud.vowelWidth - a.mouthWidth) * std::min(1.0f, dt * 18.0f);

    // Hysteresis + min-hold multi-viseme lip-sync state machine:
    // Speech transitions cleanly across:
    //   Closed (0) -> [F/V (10) on fricatives] / [Half-Open Eh (8)] -> Oh (3) / Ah (2) / Ee (9) -> Fangs (6, Chaos only)!
    a.mouthHoldTimer = std::max(0.0f, a.mouthHoldTimer - dt);
    a.mouthBlend = std::min(1.0f, a.mouthBlend + dt / 0.038f);
    float mo = a.mouthOpen;
    float mw = a.mouthWidth;
    float fr = aud.fricative;
    bool allowFangs = (g_mood.load() == 5); // Fangs / wide mouth only during Chaos mood!
    bool hasEh = (g_sprites.mouth[8].id != 0);
    bool hasEe = (g_sprites.mouth[9].id != 0);
    bool hasFv = (g_sprites.mouth[10].id != 0);
    auto pickOpenVowel = [&]() -> int {
        if (mw < 0.38f) return 3;          // Rounded Oh / Oo
        if (hasEe && mw > 0.56f) return 9; // Bright stretched Ee (teeth visible)
        return 2;                          // Central open Ah
    };
    int curM = a.mouthState;
    if (curM == 1) curM = hasEh ? 8 : 2;
    if (curM == 8 && !hasEh) curM = 2;
    if (curM == 9 && !hasEe) curM = 2;
    if (curM == 10 && !hasFv) curM = hasEh ? 8 : 2;
    if (curM == 6 && !allowFangs) curM = 2;
    int nextM = curM;

    bool wantFv = hasFv && (fr >= 0.56f) && (mo >= 0.08f) && (mo <= 0.62f);
    if (curM == 0) {
        // Snap open immediately when speech begins (zero sluggishness!)
        if (allowFangs && mo >= 0.74f) nextM = 6;
        else if (wantFv) nextM = 10;
        else if (hasEe && mo >= 0.24f && mw > 0.60f) nextM = 9;
        else if (hasEh && mo >= 0.085f && mo < 0.44f) nextM = 8;
        else if (mo >= 0.095f) nextM = pickOpenVowel();
    } else if (mo < 0.075f) {
        // Close crisply on brief silences / word boundaries so syllables articulate cleanly!
        nextM = 0;
    } else if (a.mouthHoldTimer <= 0.0f) {
        if (curM == 10) { // F/V consonant -> release quickly into vowel or Eh once voiced tone rises
            if (allowFangs && mo >= 0.74f) nextM = 6;
            else if (fr < 0.40f || mo > 0.64f) {
                if (hasEe && mo >= 0.24f && mw > 0.58f) nextM = 9;
                else if (hasEh && mo < 0.42f) nextM = 8;
                else nextM = pickOpenVowel();
            }
        } else if (curM == 8) { // Half-Open / Eh (natural conversational base)
            if (allowFangs && mo >= 0.76f) nextM = 6;
            else if (wantFv && fr >= 0.60f) nextM = 10;
            else if (hasEe && mo >= 0.26f && mw > 0.60f) nextM = 9;
            else if (mo >= 0.34f && mw < 0.34f) nextM = 3;
            else if (mo >= 0.44f) nextM = pickOpenVowel();
        } else if (curM == 2 || curM == 3 || curM == 9) { // Full vowels: Ah / Oh / Ee
            if (allowFangs && mo >= 0.78f) nextM = 6;
            else if (wantFv && fr >= 0.62f && mo < 0.52f) nextM = 10;
            else if (hasEh && curM != 9 && mo < 0.34f) nextM = 8;
            else if (hasEh && curM == 9 && mo < 0.20f) nextM = 8;
            else if (curM == 2) {
                if (mw < 0.35f) nextM = 3;
                else if (hasEe && mw > 0.60f) nextM = 9;
            } else if (curM == 3) {
                if (hasEe && mw > 0.60f) nextM = 9;
                else if (mw > 0.45f) nextM = 2;
            } else if (curM == 9) {
                if (mw < 0.35f) nextM = 3;
                else if (mw < 0.50f && mo >= 0.42f) nextM = 2;
                else if (hasEh && mw < 0.50f) nextM = 8;
            }
        } else if (curM == 6) { // Fangs (Chaos only)
            if (hasEh && mo < 0.34f) nextM = 8;
            else if (mo < 0.64f) nextM = pickOpenVowel();
        }
    }
    if (nextM != a.mouthState) {
        a.prevMouthState = a.mouthState;
        a.mouthState = nextM;
        a.mouthBlend = 0.0f;
        a.mouthHoldTimer = (nextM == 0) ? 0.030f : 0.042f;
    }

    // Secondary bounce spring (triggered by speech onset + high energy + Spacebar)
    float bounceTarget = aud.level * 0.55f * moodEnergy;
    float bounceKick = aud.burst * 9.5f * moodEnergy + g_manualPulse * 4.0f;
    float kBounce = 140.0f, dBounce = 14.0f;
    float bounceAcc = (bounceTarget - a.bounceY) * kBounce - a.bounceVel * dBounce + bounceKick;
    a.bounceVel += bounceAcc * dt;
    a.bounceY = clampf(a.bounceY + a.bounceVel * dt, -0.35f, 1.1f);

    // Secondary hair/prop sway springs driven by head acceleration
    float yawVel = (a.yaw - a.prevYaw) / std::max(0.001f, dt);
    float pitchVel = (a.pitch - a.prevPitch) / std::max(0.001f, dt);
    float rollVel = (a.roll - a.prevRoll) / std::max(0.001f, dt);
    a.prevYaw = a.yaw; a.prevPitch = a.pitch; a.prevRoll = a.roll;

    float kSway = 75.0f, dSway = 8.5f;
    float fx = (-yawVel * 0.45f - rollVel * 0.55f) - a.swayX * kSway - a.swayVelX * dSway;
    float fy = (pitchVel * 0.45f + a.bounceVel * 0.28f) - a.swayY * kSway - a.swayVelY * dSway;
    a.swayVelX += fx * dt;
    a.swayVelY += fy * dt;
    a.swayX = clampf(a.swayX + a.swayVelX * dt, -1.2f, 1.2f);
    a.swayY = clampf(a.swayY + a.swayVelY * dt, -1.2f, 1.2f);

    // Expression particles (Hearts in Happy mode, Sparkles in Hyped mode, Zzz in Cozy)
    if (g_mood == 2 || g_mood == 3 || g_mood == 4) {
        a.particleSpawnAcc += dt * ((g_mood == 3) ? 4.5f : 2.2f);
        while (a.particleSpawnAcc >= 1.0f && a.particles.size() < 24) {
            a.particleSpawnAcc -= 1.0f;
            Particle p;
            p.x = 0.22f + (float)(rand() % 620) / 1000.0f;
            p.y = 0.20f + (float)(rand() % 380) / 1000.0f;
            p.vx = ((float)(rand() % 100) / 100.0f - 0.5f) * 0.06f;
            p.vy = -0.07f - (float)(rand() % 60) / 1000.0f;
            p.life = 0.0f;
            p.maxLife = 1.4f + (float)(rand() % 900) / 1000.0f;
            p.size = 0.016f + (float)(rand() % 12) / 1000.0f;
            p.kind = (g_mood == 2) ? 0 : ((g_mood == 3) ? 1 : 2);
            a.particles.push_back(p);
        }
    }
    for (auto it = a.particles.begin(); it != a.particles.end(); ) {
        it->life += dt;
        it->x += it->vx * dt + std::sin(a.time * 3.0f + it->life * 4.0f) * 0.015f * dt;
        it->y += it->vy * dt;
        if (it->life >= it->maxLife) it = a.particles.erase(it);
        else ++it;
    }
}

// ============================================================================
// OpenGL Drawing Helpers (Mesh, Face-Locked Eyes/Mouth, Expressions, HUD)
// ============================================================================

struct ViewportRect {
    float x0, y0, w, h; // Avatar quad in pixel space (top-left origin)
};

static Vec2 uvToScreen(Vec2 p, const ViewportRect& vp) {
    return {vp.x0 + p.x * vp.w, vp.y0 + p.y * vp.h};
}

static void drawFilledEllipse(float cx, float cy, float rx, float ry, float angleRad,
                              float r, float g, float b, float a, int segs = 24) {
    float cs = std::cos(angleRad), sn = std::sin(angleRad);
    glColor4f(r * a, g * a, b * a, a);
    glBegin(GL_TRIANGLE_FAN);
    glVertex2f(cx, cy);
    for (int i = 0; i <= segs; ++i) {
        float t = (float)i / (float)segs * 2.0f * (float)M_PI;
        float lx = std::cos(t) * rx;
        float ly = std::sin(t) * ry;
        glVertex2f(cx + lx * cs - ly * sn, cy + lx * sn + ly * cs);
    }
    glEnd();
}

static void drawSoftGlow(float cx, float cy, float rx, float ry, float angleRad,
                         float r, float g, float b, float centerAlpha, int segs = 24) {
    float cs = std::cos(angleRad), sn = std::sin(angleRad);
    glBegin(GL_TRIANGLE_FAN);
    glColor4f(r * centerAlpha, g * centerAlpha, b * centerAlpha, centerAlpha);
    glVertex2f(cx, cy);
    glColor4f(0.0f, 0.0f, 0.0f, 0.0f);
    for (int i = 0; i <= segs; ++i) {
        float t = (float)i / (float)segs * 2.0f * (float)M_PI;
        float lx = std::cos(t) * rx;
        float ly = std::sin(t) * ry;
        glVertex2f(cx + lx * cs - ly * sn, cy + lx * sn + ly * cs);
    }
    glEnd();
}

static void drawEyeOverlay(float ex, float ey, float ew, float eh, float blink,
                           const AnimState& a, const RigConfig& r, const ViewportRect& vp) {
    Vec2 center = uvToScreen(deformUV(ex, ey, a, r), vp);
    float faceRad = (r.faceAngleDeg * (float)M_PI / 180.0f) + a.roll * 0.22f;
    float cs = std::cos(faceRad), sn = std::sin(faceRad);
    float rx = ew * 0.54f * vp.w;
    float ry = eh * 0.62f * vp.h;

    auto toWorld = [&](float lx, float ly) -> Vec2 {
        return {center.x + lx * cs - ly * sn, center.y + lx * sn + ly * cs};
    };

    // Subtle specular eye glint that tracks gaze when eyes are open
    if (blink < 0.65f) {
        float glintAlpha = (1.0f - blink / 0.65f) * 0.42f;
        float gx = a.gazeX * rx * 0.22f;
        float gy = -a.gazeY * ry * 0.22f;
        Vec2 gp = toWorld(gx - rx * 0.14f, gy - ry * 0.12f);
        float gr = std::max(2.0f, ry * 0.28f);
        if (g_mood == 5) {
            drawSoftGlow(gp.x, gp.y, gr * 2.2f, gr * 2.2f, 0.0f, 1.0f, 0.22f, 0.45f, glintAlpha * 1.4f, 16);
        } else {
            drawSoftGlow(gp.x, gp.y, gr * 1.8f, gr * 1.8f, 0.0f, 1.0f, 0.96f, 0.80f, glintAlpha, 14);
        }
    }

    if (blink <= 0.03f) return;

    // Smooth upper eyelid closing downward along the tilted face axis
    float cover = clampf(blink, 0.0f, 1.0f);
    float lidAlpha = smoothstep(0.03f, 0.20f, cover);
    float yFeatherTop = -ry * 1.35f;
    float ySolidTop   = -ry * 0.95f;
    float yBot        = -ry * 0.72f + cover * (ry * 1.48f);

    // 1) Top feathered transition into upper lid skin (no hard seam)
    const int segs = 18;
    glBegin(GL_TRIANGLE_STRIP);
    for (int i = 0; i <= segs; ++i) {
        float u = (float)i / (float)segs * 2.0f - 1.0f;
        float arch = (1.0f - u * u);
        float edgeFade = smoothstep(1.0f, 0.68f, std::fabs(u));
        float lx = u * rx * 1.02f;
        float y0 = yFeatherTop + (1.0f - arch) * ry * 0.30f;
        float y1 = ySolidTop   + (1.0f - arch) * ry * 0.22f;
        Vec2 p0 = toWorld(lx, y0);
        Vec2 p1 = toWorld(lx, y1);
        glColor4f(r.skinR, r.skinG, r.skinB, 0.0f);
        glVertex2f(p0.x, p0.y);
        glColor4f(r.skinR, r.skinG, r.skinB, 0.99f * edgeFade * lidAlpha);
        glVertex2f(p1.x, p1.y);
    }
    glEnd();

    // 2) Fully opaque eyelid skin covering the iris cleanly as lid descends
    glBegin(GL_TRIANGLE_STRIP);
    for (int i = 0; i <= segs; ++i) {
        float u = (float)i / (float)segs * 2.0f - 1.0f;
        float arch = (1.0f - u * u);
        float edgeFade = smoothstep(1.0f, 0.72f, std::fabs(u));
        float lx = u * rx * 1.02f;
        float y1 = ySolidTop + (1.0f - arch) * ry * 0.22f;
        float smileCurve = (a.smile > 0.45f && cover > 0.55f)
            ? (-arch * ry * 0.42f * a.smile)
            : (arch * ry * 0.14f);
        float y2 = yBot + smileCurve - (1.0f - arch) * ry * 0.12f;
        if (y2 < y1) y2 = y1;
        Vec2 p1 = toWorld(lx, y1);
        Vec2 p2 = toWorld(lx, y2);
        glColor4f(r.skinR, r.skinG, r.skinB, 0.99f * edgeFade * lidAlpha);
        glVertex2f(p1.x, p1.y);
        glColor4f(r.skinR * 0.96f, r.skinG * 0.94f, r.skinB * 0.94f, 0.99f * edgeFade * lidAlpha);
        glVertex2f(p2.x, p2.y);
    }
    glEnd();

    // 3) Crisp curved anime eyelash line along the lower edge of the closing lid
    float lashThick = std::max(1.8f, ry * 0.24f) * smoothstep(0.05f, 0.35f, cover);
    glBegin(GL_TRIANGLE_STRIP);
    for (int i = 0; i <= segs; ++i) {
        float u = (float)i / (float)segs * 2.0f - 1.0f;
        float arch = (1.0f - u * u);
        float lx = u * rx * 0.92f;
        float smileCurve = (a.smile > 0.45f && cover > 0.55f)
            ? (-arch * ry * 0.42f * a.smile)
            : (arch * ry * 0.14f);
        float cy = yBot + smileCurve - (1.0f - arch) * ry * 0.10f;
        float t = lashThick * (0.25f + 0.75f * arch);
        Vec2 p1 = toWorld(lx, cy - t * 0.65f);
        Vec2 p2 = toWorld(lx, cy + t * 0.55f);
        glColor4f(r.lashR, r.lashG, r.lashB, 0.92f * smoothstep(0.08f, 0.28f, cover));
        glVertex2f(p1.x, p1.y);
        glVertex2f(p2.x, p2.y);
    }
    glEnd();
}

static void drawMouthOverlay(const AnimState& a, const RigConfig& r, const ViewportRect& vp) {
    float open = clampf(a.mouthOpen, 0.0f, 1.0f);
    if (open < 0.045f) return;

    Vec2 center = uvToScreen(deformUV(r.mouthX, r.mouthY, a, r), vp);
    float faceRad = (r.faceAngleDeg * (float)M_PI / 180.0f) + a.roll * 0.22f;
    float cs = std::cos(faceRad), sn = std::sin(faceRad);

    // Morph width & height by vowel estimate (O = narrower/rounder, A/E = wider) + smile
    float widthScale = 0.62f + a.mouthWidth * 0.46f + a.smile * 0.18f;
    float mw = r.mouthW * 0.52f * vp.w * widthScale * (0.65f + 0.35f * open);
    float mh = r.mouthH * 0.56f * vp.h * (0.18f + 0.92f * open);
    float alpha = smoothstep(0.045f, 0.14f, open);

    auto toWorld = [&](float lx, float ly) -> Vec2 {
        return {center.x + lx * cs - ly * sn, center.y + lx * sn + ly * cs};
    };

    // Soft skin patch to cleanly mask the static closed smile line underneath
    drawSoftGlow(center.x, center.y + mh * 0.15f * cs, mw * 1.48f, std::max(mw * 0.72f, mh * 1.55f),
                 faceRad, r.skinR, r.skinG, r.skinB, 0.92f * alpha, 20);

    // Anime D-shaped open mouth (slight gentle smile curve on top lip, deeper rounded bottom)
    const int segs = 22;
    auto mouthPt = [&](float t) -> Vec2 {
        float ang = t * 2.0f * (float)M_PI;
        float sx = std::cos(ang);
        float sy = std::sin(ang);
        // Flatten top lip slightly, round bottom jaw
        float ly = (sy < 0.0f) ? (sy * mh * 0.48f + (1.0f - sx * sx) * mh * 0.16f) : (sy * mh * 1.18f);
        float lx = sx * mw;
        return toWorld(lx, ly + mh * 0.15f);
    };

    // Dark burgundy mouth interior
    glColor4f(0.24f, 0.055f, 0.095f, 0.96f * alpha);
    glBegin(GL_TRIANGLE_FAN);
    Vec2 mid = toWorld(0.0f, mh * 0.28f);
    glVertex2f(mid.x, mid.y);
    for (int i = 0; i <= segs; ++i) {
        Vec2 p = mouthPt((float)i / (float)segs);
        glVertex2f(p.x, p.y);
    }
    glEnd();

    // Warm coral anime tongue inside lower mouth when open enough
    if (open > 0.18f) {
        Vec2 tc = toWorld(0.0f, mh * 0.70f);
        drawFilledEllipse(tc.x, tc.y, mw * 0.58f, mh * 0.46f, faceRad,
                          0.84f, 0.34f, 0.40f, 0.90f * smoothstep(0.18f, 0.38f, open), 16);
    }

    // Subtle upper teeth highlight when wide/expressive
    if (open > 0.28f) {
        float ta = 0.85f * smoothstep(0.28f, 0.50f, open);
        glColor4f(1.0f, 0.94f, 0.92f, ta);
        glBegin(GL_TRIANGLE_STRIP);
        for (int i = 0; i <= 10; ++i) {
            float u = (float)i / 10.0f * 1.32f - 0.66f;
            float arch = (1.0f - (u / 0.72f) * (u / 0.72f));
            Vec2 p1 = toWorld(u * mw, -mh * 0.12f);
            Vec2 p2 = toWorld(u * mw, mh * (0.14f + 0.12f * arch));
            glVertex2f(p1.x, p1.y);
            glVertex2f(p2.x, p2.y);
        }
        glEnd();
    }

    // Soft warm-brown lip outline matching painterly anime style
    glColor4f(0.36f, 0.11f, 0.10f, 0.68f * alpha);
    glLineWidth(1.4f);
    glBegin(GL_LINE_STRIP);
    for (int i = 0; i <= segs; ++i) {
        Vec2 p = mouthPt((float)i / (float)segs);
        glVertex2f(p.x, p.y);
    }
    glEnd();
}

static void drawHeart(float cx, float cy, float s, float alpha) {
    glColor4f(1.0f * alpha, 0.32f * alpha, 0.64f * alpha, alpha);
    glBegin(GL_TRIANGLE_FAN);
    glVertex2f(cx, cy + s * 0.15f);
    for (int i = 0; i <= 24; ++i) {
        float t = (float)i / 24.0f * 2.0f * (float)M_PI;
        float x = 16.0f * std::pow(std::sin(t), 3.0f);
        float y = -(13.0f * std::cos(t) - 5.0f * std::cos(2.0f * t) - 2.0f * std::cos(3.0f * t) - std::cos(4.0f * t));
        glVertex2f(cx + x * s * 0.06f, cy + y * s * 0.06f);
    }
    glEnd();
}

static void drawSparkle(float cx, float cy, float s, float alpha) {
    glColor4f(1.0f * alpha, 0.88f * alpha, 0.35f * alpha, alpha);
    glBegin(GL_TRIANGLE_FAN);
    glVertex2f(cx, cy);
    for (int i = 0; i <= 8; ++i) {
        float ang = (float)i * (float)M_PI / 4.0f;
        float rad = (i % 2 == 0) ? s : s * 0.28f;
        glVertex2f(cx + std::cos(ang) * rad, cy + std::sin(ang) * rad);
    }
    glEnd();
}

static void drawTexturedQuadRot(const AvatarTexture& tex, float cx, float cy,
                                float w, float h, float angleRad, float alpha = 1.0f) {
    if (tex.id == 0 || alpha <= 0.01f) return;
    float cs = std::cos(angleRad), sn = std::sin(angleRad);
    float hw = w * 0.5f, hh = h * 0.5f;
    auto pt = [&](float lx, float ly) -> Vec2 {
        return {cx + lx * cs - ly * sn, cy + lx * sn + ly * cs};
    };
    Vec2 p0 = pt(-hw, -hh), p1 = pt(hw, -hh), p2 = pt(hw, hh), p3 = pt(-hw, hh);
    glEnable(GL_TEXTURE_2D);
    glBindTexture(GL_TEXTURE_2D, tex.id);
    glColor4f(alpha, alpha, alpha, alpha);
    glBegin(GL_QUADS);
    glTexCoord2f(0.0f, 0.0f); glVertex2f(p0.x, p0.y);
    glTexCoord2f(1.0f, 0.0f); glVertex2f(p1.x, p1.y);
    glTexCoord2f(1.0f, 1.0f); glVertex2f(p2.x, p2.y);
    glTexCoord2f(0.0f, 1.0f); glVertex2f(p3.x, p3.y);
    glEnd();
    glDisable(GL_TEXTURE_2D);
}

static void drawSpriteEye(bool isLeft, float ex, float ey, float ew, float eh, float blink,
                          const AnimState& a, const RigConfig& r, const ViewportRect& vp) {
    Vec2 center = uvToScreen(deformUV(ex, ey, a, r), vp);
    float faceRad = (r.faceAngleDeg * (float)M_PI / 180.0f) + a.roll * 0.22f;
    float cs = std::cos(faceRad), sn = std::sin(faceRad);

    // Subtle gaze shift inside eye socket
    float w = ew * vp.w;
    float h = eh * vp.h;
    float gx = a.gazeX * w * 0.06f;
    float gy = -a.gazeY * h * 0.06f;
    float cx = center.x + gx * cs - gy * sn;
    float cy = center.y + gx * sn + gy * cs;

    // Choose real drawn eye sprite state
    // 0=open, 1=happy (^ ^), 2=smug/half-lid, 3=closed (u u)
    int idx = 0;
    float scaleY = 1.0f;
    if (blink > 0.62f) {
        idx = (g_mood == 2 || a.smile > 0.52f) ? 1 : 3;
        scaleY = 0.96f;
    } else if (blink > 0.28f || g_mood == 4 || g_mood == 5) {
        idx = 2;
        scaleY = (blink > 0.28f) ? (1.0f - (blink - 0.28f) * 0.55f) : 0.98f;
    } else {
        idx = 0;
        // Smooth vertical lid compression just before blink snaps to smug/closed
        scaleY = 1.0f - blink * 0.95f + a.brow * 0.08f;
    }

    // Graceful fallback when an avatar provides only a subset of eye sprites (e.g. Open + Blink only)
    auto pickEye = [&](int want) -> const AvatarTexture& {
        const AvatarTexture* primary = isLeft ? g_sprites.eyeL : g_sprites.eyeR;
        const AvatarTexture* other   = isLeft ? g_sprites.eyeR : g_sprites.eyeL;
        auto tryIdx = [&](int k) -> const AvatarTexture* {
            if (primary[k].id != 0) return &primary[k];
            if (other[k].id != 0) return &other[k];
            return nullptr;
        };
        if (const auto* t = tryIdx(want)) return *t;
        if (want == 1) { // Happy -> Closed -> Smug -> Open (squished)
            if (const auto* t = tryIdx(3)) return *t;
            if (const auto* t = tryIdx(2)) return *t;
            scaleY *= 0.22f;
            if (const auto* t = tryIdx(0)) return *t;
        } else if (want == 3) { // Closed -> Happy -> Smug -> Open (squished)
            if (const auto* t = tryIdx(1)) return *t;
            if (const auto* t = tryIdx(2)) return *t;
            scaleY *= 0.18f;
            if (const auto* t = tryIdx(0)) return *t;
        } else if (want == 2) { // Smug/Half-lid -> Open (lowered) -> Closed
            if (const auto* t = tryIdx(0)) { scaleY *= 0.72f; return *t; }
            if (const auto* t = tryIdx(3)) return *t;
        } else {
            for (int k = 0; k < 4; ++k) if (const auto* t = tryIdx(k)) return *t;
        }
        return primary[0];
    };
    const AvatarTexture& tex = pickEye(idx);
    drawTexturedQuadRot(tex, cx, cy, w, h * clampf(scaleY, 0.15f, 1.15f), faceRad, 1.0f);
}

static void drawSpriteMouth(const AnimState& a, const RigConfig& r, const ViewportRect& vp) {
    Vec2 center = uvToScreen(deformUV(r.mouthX, r.mouthY, a, r), vp);
    float faceRad = (r.faceAngleDeg * (float)M_PI / 180.0f) + a.roll * 0.22f;
    float open = clampf(a.mouthOpen, 0.0f, 1.0f);

    // Select real art mouth sprite!
    // 0=closed, 1=small, 2=ah, 3=oh, 4=cat(:3), 5=blep(:P), 6=wide(fanged :D)
    int idx = 0;
    float scaleX = 1.0f, scaleY = 1.0f;
    if (open < 0.075f) {
        if (g_mood == 5) { idx = 5; scaleX = 0.92f; scaleY = 0.95f; }      // Chaos blep :P
        else if (g_mood == 2 || g_mood == 4) { idx = 4; }                // Happy/Cozy cat :3
        else { idx = 0; }                                                // Normal soft smile
    } else if (open < 0.26f) {
        idx = 1; // small open
        float t = (open - 0.075f) / 0.185f;
        scaleX = 0.85f + 0.25f * t;
        scaleY = 0.72f + 0.35f * t;
    } else if (open < 0.62f) {
        if (a.mouthWidth < 0.42f) {
            idx = 3; // rounded tall "oh"
            scaleX = 0.88f + 0.18f * open;
            scaleY = 0.82f + 0.28f * open;
        } else {
            idx = 2; // medium open "ah"
            scaleX = 0.90f + 0.22f * open;
            scaleY = 0.80f + 0.30f * open;
        }
    } else {
        idx = 6; // Wide fanged demon grin :D
        scaleX = 0.95f + 0.18f * (open - 0.62f);
        scaleY = 0.90f + 0.24f * (open - 0.62f);
    }

    const AvatarTexture& tex = g_sprites.mouth[idx];
    float aspect = (float)tex.width / (float)std::max(1, tex.height);
    float baseH = r.mouthH * vp.h * ((idx == 0 || idx == 4) ? 0.52f : 0.88f);
    float w = baseH * aspect * scaleX;
    float h = baseH * scaleY;
    // Offset slightly downward when open so upper lip stays anchored
    float yOff = (open >= 0.075f) ? (h * 0.14f) : 0.0f;
    float cs = std::cos(faceRad), sn = std::sin(faceRad);
    drawTexturedQuadRot(tex, center.x - yOff * sn, center.y + yOff * cs, w, h, faceRad, 1.0f);
}

struct RigidRigPose {
    // Body rigid transform (anchored at bottom-center waist)
    float bodyPivotX, bodyPivotY;
    float bodyTx, bodyTy;
    float bodyAngle;
    float bodyScaleX, bodyScaleY;

    // Head rigid + 2.5D yaw/pitch morph transform (attached to body at neck pivot)
    float neckWorldX, neckWorldY;
    float headAngle;
    float headYawRad;
    float headPitchRad;
    float headTx, headTy;
    float headScaleX, headScaleY;

    // Subtle 2.5D parallax offset for face features (eyes/mouth/blush) on the rigid head
    float faceParX, faceParY;
};

static RigidRigPose computeRigidPose(const AnimState& a, const RigConfig& r, const ViewportRect& vp) {
    RigidRigPose p = {};
    bool frozen = g_freezeMotion.load();
    float breath = frozen ? 0.0f : std::sin(a.breathPhase);
    float bm = frozen ? 0.0f : r.bodyBounce;
    float hm = frozen ? 0.0f : r.headMotion;

    // 1. Clean RIGID Body Motion (Optional link to Head Motion via r.linkHeadBody)
    float hy = frozen ? 0.0f : clampf(r.headYaw, 0.0f, 2.0f);
    p.bodyPivotX = vp.x0 + vp.w * 0.52f;
    p.bodyPivotY = vp.y0 + vp.h * ((g_sprites.chairBg.id != 0) ? 0.64f : 0.99f);
    if (r.linkHeadBody) {
        float bodyGain = (g_sprites.chairBg.id != 0) ? 1.0f : 1.40f;
        p.bodyTx = (a.yaw * hy * vp.w * 0.010f + a.swayX * vp.w * 0.005f) * hm * bodyGain;
        p.bodyTy = -a.bounceY * vp.h * 0.012f * bm;
        p.bodyAngle = (a.roll * 0.048f + a.yaw * hy * 0.016f + std::sin(a.time * 0.85f) * 0.010f) * hm * bodyGain;
    } else {
        p.bodyTx = 0.0f;
        p.bodyTy = -a.bounceY * vp.h * 0.010f * bm;
        p.bodyAngle = 0.0f;
    }
    p.bodyScaleX = 1.0f;
    p.bodyScaleY = 1.0f;

    // Transform neck pivot from body space to screen space so head stays 100% locked to the neck!
    float nlx = (vp.x0 + r.headPivotX * vp.w - p.bodyPivotX) * p.bodyScaleX;
    float nly = (vp.y0 + r.headPivotY * vp.h - p.bodyPivotY) * p.bodyScaleY;
    float bcs = std::cos(p.bodyAngle), bsn = std::sin(p.bodyAngle);
    p.neckWorldX = p.bodyPivotX + p.bodyTx + nlx * bcs - nly * bsn;
    p.neckWorldY = p.bodyPivotY + p.bodyTy + nlx * bsn + nly * bcs;

    // 2. Clean RIGID + 2.5D Spherical Yaw/Pitch Head Motion pivoting directly at neck
    float faceSpan = clampf(std::fabs(r.eyeRX - r.eyeLX), 0.045f, 0.22f);
    // Use a gentle power curve for 2.5D yaw/pitch so lowering Head Motion (e.g. 0.3) tames roll/sway without killing head turns!
    float turnScale = (hm <= 0.001f) ? 0.0f : std::pow(hm, 0.60f);
    float baseRotRad = r.headRotDeg * (float)M_PI / 180.0f;
    float rollGain = 0.20f + 0.18f * a.trackBlend; // Gentle (~5-7 deg) in Auto mode, expressive (~22 deg) in Face Tracking
    float yawTilt  = (0.035f + 0.065f * a.trackBlend) * a.yaw * hy; // Subtle natural lean when turning left/right
    float dynHeadRot = clampf(a.roll * rollGain * hm + yawTilt * turnScale, -0.42f, 0.42f);
    p.headAngle = p.bodyAngle + baseRotRad + dynHeadRot;
    // 2.5D Spherical Yaw & Pitch angles (scaled by r.headYaw: 0 = disabled, 1 = normal, up to 2 = extra expressive!)
    float yawGain   = 0.25f + 0.45f * a.trackBlend;
    float pitchGain = 0.18f + 0.38f * a.trackBlend;
    p.headYawRad   = (frozen || hy <= 0.001f) ? 0.0f : clampf(a.yaw * yawGain * turnScale * hy, -0.78f, 0.78f);
    p.headPitchRad = frozen ? 0.0f : clampf(a.pitch * pitchGain * turnScale, -0.58f, 0.58f);
    p.headTx = r.headOffX * vp.w + (a.yaw * hy * faceSpan * 0.42f * vp.w) * turnScale;
    p.headTy = r.headOffY * vp.h - (a.pitch * faceSpan * 0.22f * vp.h) * turnScale;
    p.headScaleX = p.bodyScaleX * r.headScale;
    p.headScaleY = p.bodyScaleY * r.headScale;

    // Zero separate face sliding: eyes, mouth, blush, and bangs stay 100% locked to the 2.5D head dome!
    p.faceParX = 0.0f;
    p.faceParY = 0.0f;
    return p;
}

// Smooth 2.5D spherical yaw + pitch projection in normalized UV space (scales automatically to any avatar head size!)
static Vec2 evalHeadYaw25D(float u, float v, const RigidRigPose& p, const RigConfig& r, float zExtra = 0.0f) {
    float theta = p.headYawRad;
    float phi   = p.headPitchRad;
    if (std::fabs(theta) < 1e-4f && std::fabs(phi) < 1e-4f) return {u, v};

    // Scale 3D head sphere tightly to this avatar's actual face span (works identically on bust & full-body avatars!)
    float faceSpan = clampf(std::fabs(r.eyeRX - r.eyeLX), 0.045f, 0.22f);
    float sphereRx = faceSpan * 1.22f;
    float sphereRy = faceSpan * 1.15f;

    // Center the 3D head sphere right on the nose bridge between eyes and mouth
    float cx = (r.eyeLX + r.eyeRX) * 0.5f;
    float cy = (r.eyeLY + r.eyeRY) * 0.35f + r.mouthY * 0.30f;
    float nx = (u - cx) / sphereRx;
    float ny = (v - cy) / sphereRy;
    float r2 = nx * nx + ny * ny;

    // True 3D spherical face dome: center (nose/eyes/mouth) sweeps boldly while ears/outer hair stay back!
    float dome = (r2 < 1.0f)
        ? (0.28f + 0.72f * std::sqrt(std::max(0.0f, 1.0f - r2 * 0.85f)))
        : (0.48f * std::exp(-1.15f * (r2 - 1.0f)));
    // Keep only the lower neck below the chin softly anchored so the entire face turns freely
    float chinV = std::max(r.mouthY + faceSpan * 0.28f, r.headPivotY + faceSpan * 0.10f);
    float neckHold = smoothstep(chinV + faceSpan * 0.70f, chinV - faceSpan * 0.15f, v);
    float z = dome * (0.20f + 0.80f * neckHold);

    float csY = std::cos(theta);
    float snY = std::sin(theta);
    float csP = std::cos(phi);
    float snP = std::sin(phi);

    // True 3D spherical projection: horizontal foreshortening (cos-1) + strong nose-centered dome turn + layered depth parallax
    float sweepX = faceSpan * 0.95f * snY;
    float sweepY = -faceSpan * 0.55f * snP;
    float farTuck = -(0.10f * faceSpan) * nx * nx * snY * dome;
    float du = ((u - cx) * (csY - 1.0f) * (0.45f + 0.55f * dome))
             + (z * (0.78f + zExtra)) * sweepX
             + farTuck;
    float dv = ((v - cy) * (csP - 1.0f) * (0.35f + 0.65f * dome))
             + (z * (0.72f + zExtra * 0.80f)) * sweepY;
    return {u + du, v + dv};
}

static Vec2 headUvToScreen(float u, float v, const RigidRigPose& p, const RigConfig& r, const ViewportRect& vp,
                           float zExtra = 0.0f) {
    Vec2 uv = evalHeadYaw25D(u, v, p, r, zExtra);
    float lx = (uv.x - r.headPivotX) * vp.w * p.headScaleX;
    float ly = (uv.y - r.headPivotY) * vp.h * p.headScaleY;
    float cs = std::cos(p.headAngle), sn = std::sin(p.headAngle);
    return {
        p.neckWorldX + p.headTx + lx * cs - ly * sn,
        p.neckWorldY + p.headTy + lx * sn + ly * cs
    };
}

static void drawHeadLayer25D(const AvatarTexture& tex, const ViewportRect& vp,
                             const RigidRigPose& p, const RigConfig& r,
                             float zExtra = 0.0f, float alpha = 1.0f) {
    if (tex.id == 0 || alpha <= 0.01f) return;
    if (tex.u1 <= tex.u0 || tex.v1 <= tex.v0) return;
    const int GX = 32, GY = 32;
    float duSpan = tex.u1 - tex.u0;
    float dvSpan = tex.v1 - tex.v0;
    glEnable(GL_TEXTURE_2D);
    glBindTexture(GL_TEXTURE_2D, tex.id);
    glColor4f(alpha, alpha, alpha, alpha);
    for (int iy = 0; iy < GY; ++iy) {
        float t0 = (float)iy / (float)GY;
        float t1 = (float)(iy + 1) / (float)GY;
        float v0 = tex.v0 + t0 * dvSpan;
        float v1 = tex.v0 + t1 * dvSpan;
        glBegin(GL_TRIANGLE_STRIP);
        for (int ix = 0; ix <= GX; ++ix) {
            float s = (float)ix / (float)GX;
            float u = tex.u0 + s * duSpan;
            Vec2 q0 = headUvToScreen(u, v0, p, r, vp, zExtra);
            Vec2 q1 = headUvToScreen(u, v1, p, r, vp, zExtra);
            glTexCoord2f(s, t0); glVertex2f(q0.x, q0.y);
            glTexCoord2f(s, t1); glVertex2f(q1.x, q1.y);
        }
        glEnd();
    }
    glDisable(GL_TEXTURE_2D);
}

static void drawFullLayerRigid(const AvatarTexture& tex, const ViewportRect& vp,
                               float pivotX, float pivotY, float dstPivotX, float dstPivotY,
                               float angleRad, float scaleX, float scaleY, float alpha = 1.0f) {
    if (tex.id == 0 || alpha <= 0.01f) return;
    if (tex.u1 <= tex.u0 || tex.v1 <= tex.v0) return;
    float cs = std::cos(angleRad), sn = std::sin(angleRad);
    auto xform = [&](float sx, float sy) -> Vec2 {
        float lx = (sx - pivotX) * scaleX;
        float ly = (sy - pivotY) * scaleY;
        return {dstPivotX + lx * cs - ly * sn, dstPivotY + lx * sn + ly * cs};
    };
    float rx0 = vp.x0 + tex.u0 * vp.w;
    float ry0 = vp.y0 + tex.v0 * vp.h;
    float rx1 = vp.x0 + tex.u1 * vp.w;
    float ry1 = vp.y0 + tex.v1 * vp.h;
    Vec2 p0 = xform(rx0, ry0);
    Vec2 p1 = xform(rx1, ry0);
    Vec2 p2 = xform(rx1, ry1);
    Vec2 p3 = xform(rx0, ry1);
    glEnable(GL_TEXTURE_2D);
    glBindTexture(GL_TEXTURE_2D, tex.id);
    glColor4f(alpha, alpha, alpha, alpha);
    glBegin(GL_QUADS);
    glTexCoord2f(0.0f, 0.0f); glVertex2f(p0.x, p0.y);
    glTexCoord2f(1.0f, 0.0f); glVertex2f(p1.x, p1.y);
    glTexCoord2f(1.0f, 1.0f); glVertex2f(p2.x, p2.y);
    glTexCoord2f(0.0f, 1.0f); glVertex2f(p3.x, p3.y);
    glEnd();
    glDisable(GL_TEXTURE_2D);
}

static void drawSpriteEyeRigid(bool isLeft, float ex, float ey, float ew, float eh, float blink,
                               const AnimState& a, const RigConfig& r, const ViewportRect& vp,
                               const RigidRigPose& pose) {
    Vec2 center = headUvToScreen(ex, ey, pose, r, vp, 0.10f);
    float faceRad = (r.faceAngleDeg * (float)M_PI / 180.0f) + pose.headAngle;

    // 3D perspective eye width foreshortening (far eye narrows slightly, near eye broadens subtly)
    float yawCs = std::cos(pose.headYawRad), yawSn = std::sin(pose.headYawRad);
    float eyeYawScaleX = clampf(yawCs + (isLeft ? 0.22f : -0.22f) * yawSn, 0.72f, 1.10f);
    float w = ew * vp.w * pose.headScaleX * eyeYawScaleX;
    float h = eh * vp.h * pose.headScaleY;
    float cx = center.x;
    float cy = center.y;

    int idx = 0;
    float scaleY = 1.0f;
    int testE = g_testEye.load();
    int mood = g_mood.load();
    float closeTh = clampf(r.blinkThresh, 0.25f, 0.90f);
    float halfTh  = closeTh * 0.78f;
    float deadTh  = closeTh * 0.50f;

    // Use held-wink state from updateAnim; when NOT holding a deliberate wink, synchronize both eyes
    // so normal blinks always close symmetrically and never flash as an accidental 1-frame wink!
    bool winkL = a.winkActiveL;
    bool winkR = a.winkActiveR;
    float effBlink = (winkL || winkR) ? blink : ((a.blinkL + a.blinkR) * 0.5f);

    const AvatarTexture& sampleEye = isLeft ? g_sprites.eyeL[0] : g_sprites.eyeR[0];
    bool exactCutout = (r.headMotion < 0.05f) || (sampleEye.width == 128 && sampleEye.height == 96);
    if (testE >= 0) {
        if (testE == 4) idx = isLeft ? 1 : 0;      // Wink Left test
        else if (testE == 5) idx = isLeft ? 0 : 1; // Wink Right test
        else idx = std::min(3, testE);
        scaleY = 1.0f;
    } else if (winkL || winkR) {
        bool thisEyeWinking = (isLeft && winkL) || (!isLeft && winkR);
        if (thisEyeWinking) {
            idx = (mood == 4) ? 3 : 1; // Cute happy curved wink (^), or peaceful closed in Cozy mode
            scaleY = exactCutout ? 1.0f : 0.98f;
        } else {
            // Suppress cheek-scrunch cross-talk on the open eye so the wink pops clearly!
            idx = (mood == 4 || mood == 5) ? 2 : 0;
            scaleY = exactCutout ? 1.0f : 1.02f;
        }
    } else if (effBlink >= closeTh) {
        idx = (mood == 2 || a.smile > 0.55f) ? 1 : 3;
        scaleY = exactCutout ? 1.0f : 0.98f;
    } else if (effBlink >= halfTh || mood == 4 || mood == 5) {
        idx = 2;
        scaleY = exactCutout ? 1.0f : ((effBlink >= halfTh) ? (1.0f - ((effBlink - halfTh) / std::max(0.05f, closeTh - halfTh)) * 0.22f) : 0.98f);
    } else {
        idx = 0;
        // Deadzone ignores normal resting MediaPipe eyelid noise so wide-open eyes stay crisp and open!
        float preBlink = clampf((effBlink - deadTh) / std::max(0.05f, halfTh - deadTh), 0.0f, 1.0f);
        scaleY = exactCutout ? 1.0f : (1.0f - preBlink * 0.18f + a.brow * 0.06f);
    }

    // Graceful fallback when an avatar provides only a subset of eye sprites (e.g. Open + Blink only)
    auto pickEye = [&](int want) -> const AvatarTexture& {
        const AvatarTexture* primary = isLeft ? g_sprites.eyeL : g_sprites.eyeR;
        const AvatarTexture* other   = isLeft ? g_sprites.eyeR : g_sprites.eyeL;
        auto tryIdx = [&](int k) -> const AvatarTexture* {
            if (primary[k].id != 0) return &primary[k];
            if (other[k].id != 0) return &other[k];
            return nullptr;
        };
        if (const auto* t = tryIdx(want)) return *t;
        if (want == 1) { // Happy -> Closed -> Smug -> Open (squished)
            if (const auto* t = tryIdx(3)) return *t;
            if (const auto* t = tryIdx(2)) return *t;
            scaleY *= 0.22f;
            if (const auto* t = tryIdx(0)) return *t;
        } else if (want == 3) { // Closed -> Happy -> Smug -> Open (squished)
            if (const auto* t = tryIdx(1)) return *t;
            if (const auto* t = tryIdx(2)) return *t;
            scaleY *= 0.18f;
            if (const auto* t = tryIdx(0)) return *t;
        } else if (want == 2) { // Smug/Half-lid -> Open (lowered) -> Closed
            if (const auto* t = tryIdx(0)) { scaleY *= 0.72f; return *t; }
            if (const auto* t = tryIdx(3)) return *t;
        } else {
            for (int k = 0; k < 4; ++k) if (const auto* t = tryIdx(k)) return *t;
        }
        return primary[0];
    };
    const AvatarTexture& tex = pickEye(idx);
    drawTexturedQuadRot(tex, cx, cy, w, h * clampf(scaleY, 0.15f, 1.15f), faceRad, 1.0f);
}

static void drawSpriteMouthRigid(const AnimState& a, const RigConfig& r, const ViewportRect& vp,
                                 const RigidRigPose& pose) {
    Vec2 center = headUvToScreen(r.mouthX, r.mouthY, pose, r, vp, 0.12f);
    float faceRad = (r.faceAngleDeg * (float)M_PI / 180.0f) + pose.headAngle;
    float open = clampf(a.mouthOpen, 0.0f, 1.0f);
    bool exactCutout = (r.headMotion < 0.05f) || (g_sprites.mouth[0].width == 128 && g_sprites.mouth[0].height == 96);
    bool hasEh = (g_sprites.mouth[8].id != 0);
    int testM = g_testMouth.load();

    auto resolveIdleState = [&]() -> int {
        int mood = g_mood.load();
        if (mood == 5) return 5;
        if (g_sprites.mouth[7].id != 0 && (a.smile >= r.smileThresh || mood == 3)) return 7;
        if (mood == 2 || mood == 4) return 4;
        return 0;
    };

    auto pickMouth = [&](int want, float& sX, float& sY) -> int {
        if (want >= 0 && want < 11 && g_sprites.mouth[want].id != 0) return want;
        auto firstOf = [&](std::initializer_list<int> list) -> int {
            for (int k : list) if (g_sprites.mouth[k].id != 0) return k;
            return -1;
        };
        if (want == 8) { // Half-Open / Eh -> scaled-down Ah/Oh
            int k = firstOf({2, 3, 6, 0});
            if (k == 2 || k == 3 || k == 6) { sX *= 0.88f; sY *= 0.56f; }
            return k;
        }
        if (want == 9) { // Ee -> stretched Eh/Ah/Smile
            int k = firstOf({8, 2, 7, 0});
            if (k == 2) { sX *= 1.08f; sY *= 0.74f; }
            return k;
        }
        if (want == 10) { // F/V -> narrow subtle Eh/Closed/Ah
            int k = firstOf({8, 0, 2});
            if (k == 2 || k == 8) { sX *= 0.90f; sY *= 0.62f; }
            return k;
        }
        if (want == 1) {
            int k = firstOf({2, 6, 3, 0});
            if (k == 2 || k == 6 || k == 3) { sX *= 0.78f; sY *= 0.72f; }
            return k;
        }
        if (want == 3) {
            int k = firstOf({2, 8, 6, 0});
            if (k == 2 || k == 6) { sX *= 0.78f; sY *= 1.05f; }
            return k;
        }
        if (want == 6) {
            int k = firstOf({2, 3, 0});
            if (k == 2) { sX *= 1.10f; sY *= 1.16f; }
            return k;
        }
        if (want == 4 || want == 5 || want == 7) return firstOf({0, 7, 4, 2});
        if (want == 2) return firstOf({6, 9, 8, 3, 0});
        return firstOf({0, 1, 7, 4, 2, 9, 8, 10, 6, 3});
    };

    // Reference canvas for width-consistent pixel scaling across mixed-height mouth PNGs (e.g. 277x77 vs 278x110)
    const AvatarTexture* refTex = (g_sprites.mouth[0].id != 0) ? &g_sprites.mouth[0]
                                : ((g_sprites.mouth[2].id != 0) ? &g_sprites.mouth[2] : nullptr);
    float baseH = r.mouthH * vp.h * pose.headScaleY;
    float yawScaleX = clampf(std::cos(pose.headYawRad), 0.82f, 1.0f);
    float cs = std::cos(faceRad), sn = std::sin(faceRad);

    auto drawOneMouth = [&](int stateCode, bool isTesting, float alpha) {
        if (alpha <= 0.01f) return;
        float sX = 1.0f, sY = 1.0f;
        int want = isTesting ? std::min(10, stateCode) : ((stateCode == 0) ? resolveIdleState() : stateCode);
        if (isTesting && want == 7 && g_sprites.mouth[7].id == 0) want = 0;

        // Smooth continuous jaw-open height scaling for talking states (strictly anchored to upper lip!)
        bool isTalkingShape = (!isTesting && (want == 2 || want == 3 || want == 6 || want == 8 || want == 9 || want == 10));
        if (isTalkingShape && !exactCutout) {
            if (want == 10) {
                // F/V: keep teeth-on-lower-lip contact crisp with subtle airflow motion
                float t = clampf((open - 0.08f) / 0.50f, 0.0f, 1.0f);
                sY = 0.92f + 0.10f * t;
                sX = 0.97f + 0.05f * t;
            } else if (want == 9) {
                // Ee: subtle smile-stretch & controlled height so teeth stay crisp
                float t = clampf((open - 0.20f) / 0.65f, 0.0f, 1.0f);
                sY = 0.88f + 0.16f * t;
                sX = 0.96f + 0.07f * t;
            } else if (want == 8) {
                float t = clampf((open - 0.08f) / 0.36f, 0.0f, 1.0f);
                sY = 0.80f + 0.28f * t;
                sX = 0.95f + 0.07f * t;
            } else if (hasEh) {
                // Tall open vowels (Ah / Oh / Wide): open cleanly downward from 66% -> 100% of drawn height
                float t = clampf((open - 0.36f) / 0.60f, 0.0f, 1.0f);
                sY = 0.66f + 0.34f * t;
                sX = 0.95f + 0.06f * t;
            } else {
                // Without a dedicated half-open PNG, scale height smoothly from 46% -> 102% so quiet syllables look half-open!
                float t = clampf((open - 0.08f) / 0.76f, 0.0f, 1.0f);
                sY = 0.46f + 0.56f * t;
                sX = 0.90f + 0.11f * t;
            }
        }

        int resolved = pickMouth(want, sX, sY);
        if (resolved < 0) return;
        const AvatarTexture& tex = g_sprites.mouth[resolved];

        // Preserve true artist proportions across mixed-height mouth PNGs (e.g. 277x52 Closed/Eh/Ee/FV vs 271x136 Ah/Oh)
        // AND lock every mouth's visible upper lip to mouth_closed's upper lip so tall open mouths drop cleanly downward!
        float spriteBaseH = baseH;
        bool mixedHeight = false;
        if (refTex && refTex->width > 0 && refTex->height > 0 &&
            std::abs(tex.width - refTex->width) <= std::max(24, refTex->width / 6)) {
            if (std::abs(tex.height - refTex->height) > 2) {
                spriteBaseH = baseH * clampf((float)tex.height / (float)refTex->height, 0.45f, 3.50f);
                mixedHeight = true;
            }
        }
        float aspect = (float)tex.width / (float)std::max(1, tex.height);
        float w = spriteBaseH * aspect * sX * yawScaleX;
        float h = spriteBaseH * sY;

        float yShift = 0.0f;
        if (mixedHeight && refTex) {
            // Exact upper-lip lock relative to mouth_closed (works in both Live & Test mode!)
            float refLipY = (-0.5f + refTex->visTopFrac) * baseH;
            float curLipY = (-0.5f + tex.visTopFrac) * h;
            yShift = refLipY - curLipY;
        } else if (isTalkingShape && !exactCutout) {
            // Same-height canvas: anchor visible upper lip while jaw scales vertically
            yShift = (-0.5f + tex.visTopFrac) * (spriteBaseH - h);
        }
        drawTexturedQuadRot(tex, center.x - yShift * sn, center.y + yShift * cs, w, h, faceRad, alpha);
    };

    if (testM >= 0) {
        drawOneMouth(testM, true, 1.0f);
    } else if (a.mouthBlend < 0.99f && a.prevMouthState != a.mouthState) {
        float t = smoothstep(0.0f, 1.0f, a.mouthBlend);
        drawOneMouth(a.prevMouthState, false, 1.0f - t);
        drawOneMouth(a.mouthState, false, t);
    } else {
        drawOneMouth(a.mouthState, false, 1.0f);
    }
}

// Organic flexible tentacle strip anchored at bottom base (v=1), waving progressively to tip (v=0)
static void drawWavingTentacle(const AvatarTexture& tex, float baseX, float baseY,
                               float width, float height, float baseAngleRad,
                               bool flipX, float time, float phase, float speed,
                               float waveAmpPx, float alpha = 0.96f) {
    if (tex.id == 0 || alpha <= 0.01f) return;
    const int SEGS = 14;
    float cs = std::cos(baseAngleRad), sn = std::sin(baseAngleRad);
    float hw = width * 0.5f;

    glEnable(GL_TEXTURE_2D);
    glBindTexture(GL_TEXTURE_2D, tex.id);
    glColor4f(alpha, alpha, alpha, alpha);
    glBegin(GL_TRIANGLE_STRIP);
    for (int i = 0; i <= SEGS; ++i) {
        float t = (float)i / (float)SEGS; // 0 = base (anchored), 1 = curling tip
        float v = 1.0f - t;
        // Progressive organic S-wave growing smoothly from base (0) to tip (1)
        float flex = t * t;
        float bendX = std::sin(time * speed + phase - t * 3.1f) * waveAmpPx * flex
                    + std::cos(time * speed * 0.63f + phase * 1.4f - t * 2.0f) * (waveAmpPx * 0.35f) * flex;
        float bendY = std::sin(time * speed * 0.82f + phase + 0.8f) * (waveAmpPx * 0.22f) * t;

        float ly = -t * height + bendY;
        float lxL = -hw + bendX;
        float lxR =  hw + bendX;

        float wxL = baseX + lxL * cs - ly * sn;
        float wyL = baseY + lxL * sn + ly * cs;
        float wxR = baseX + lxR * cs - ly * sn;
        float wyR = baseY + lxR * sn + ly * cs;

        float uL = flipX ? 1.0f : 0.0f;
        float uR = flipX ? 0.0f : 1.0f;
        glTexCoord2f(uL, v); glVertex2f(wxL, wyL);
        glTexCoord2f(uR, v); glVertex2f(wxR, wyR);
    }
    glEnd();
    glDisable(GL_TEXTURE_2D);
}

static void drawNeonTentacles(const AnimState& a, const RigConfig& r, const ViewportRect& vp) {
    if (!g_showTentacles.load() || !g_sprites.hasTentacles || r.tentacleScale <= 0.01f) return;

    int mood = g_mood.load();
    float moodSpeed = (mood == 5) ? 2.15f : ((mood == 3) ? 1.85f : ((mood == 4) ? 0.72f : 1.15f));
    float moodAmp   = (mood == 5) ? 1.55f : ((mood == 3) ? 1.35f : ((mood == 4) ? 0.65f : 1.0f));
    float energyBoost = 1.0f + a.mouthOpen * 0.35f + std::max(0.0f, a.bounceY) * 0.45f;
    float spd = moodSpeed * r.tentacleSpeed;
    float amp = vp.w * 0.036f * moodAmp * energyBoost * (r.tentacleSpeed > 0.01f ? 1.0f : 0.0f);
    float tSc = r.tentacleScale;

    // Keep tentacle roots anchored in place + live placement offset & spread from Config Page
    float offX = r.tentacleOffX * vp.w;
    float offY = r.tentacleOffY * vp.h;
    float spread = r.tentacleSpread;

    // Subtle pulsing ambient glow for the built-in neon palettes (custom FX packs render pure without green tint)
    float gr = 0.0f, gg = 0.0f, gb = 0.0f;
    bool hasNeonGlow = true;
    if (r.tentacleColor == "green")         { gr = 0.14f; gg = 0.86f; gb = 0.28f; }
    else if (r.tentacleColor == "magenta")  { gr = 0.92f; gg = 0.12f; gb = 0.56f; }
    else if (r.tentacleColor == "violet")   { gr = 0.58f; gg = 0.18f; gb = 0.95f; }
    else if (r.tentacleColor == "blue")     { gr = 0.14f; gg = 0.42f; gb = 0.96f; }
    else if (r.tentacleColor == "cyan")     { gr = 0.10f; gg = 0.84f; gb = 0.92f; }
    else if (r.tentacleColor == "red")      { gr = 0.94f; gg = 0.14f; gb = 0.18f; }
    else if (r.tentacleColor == "gold")     { gr = 0.96f; gg = 0.72f; gb = 0.12f; }
    else { hasNeonGlow = false; }
    if (hasNeonGlow) {
        float glowPulse = 0.20f + 0.08f * std::sin(a.time * 2.2f) + ((mood == 5) ? 0.16f : 0.0f);
        drawSoftGlow(vp.x0 + vp.w * 0.52f + offX, vp.y0 + vp.h * 0.52f + offY,
                     vp.w * 0.66f * tSc, vp.h * 0.52f * tSc, 0.0f,
                     gr, gg, gb, glowPulse, 32);
    }

    g_lastFxHighlight.valid = false;
    int hlSlot = g_fxHighlightSlot.load();
    double hlLeft = g_fxHighlightUntil.load() - nowSeconds();
    if (hlLeft <= 0.0) hlSlot = -1;

    FxSlotMeta slotsSnap[5];
    {
        std::lock_guard<std::mutex> lk(g_rigMtx);
        for (int s = 0; s < 5; ++s) slotsSnap[s] = g_fxSlots[s];
    }

    auto drawT = [&](int slot, float rx, float ry, float wFrac, float angleDeg, float phase, float ampMul) {
        if (slot < 0 || slot >= 5 || !slotsSnap[slot].active || slotsSnap[slot].texIdx < 0) return;
        const AvatarTexture& t = g_sprites.tentacle[slotsSnap[slot].texIdx];
        bool flipX = slotsSnap[slot].flipX;
        float indSc = r.tentScale[slot];
        if (t.id == 0 || indSc <= 0.01f) return;
        float tw = vp.w * wFrac * tSc * indSc;
        float th = tw * ((float)t.height / (float)std::max(1, t.width));
        float sideSign = (rx >= 0.5f) ? 1.0f : -1.0f;
        float indX = r.tentX[slot];
        float indY = r.tentY[slot];
        float indA = r.tentAng[slot];
        float px = vp.x0 + vp.w * (rx + sideSign * spread + indX) + offX;
        float py = vp.y0 + vp.h * (ry + indY) + offY;
        float baseAngle = ((angleDeg + indA) * (float)M_PI / 180.0f) + std::sin(a.time * spd * 0.55f + phase) * 0.045f * moodAmp * (r.tentacleSpeed > 0.01f ? 1.0f : 0.0f);
        drawWavingTentacle(t, px, py,
                           tw, th, baseAngle, flipX, a.time, phase, spd, amp * ampMul, 0.95f);
        if (slot == hlSlot) {
            float cs = std::cos(baseAngle), sn = std::sin(baseAngle);
            float hw = tw * 0.5f;
            auto xpt = [&](float lx, float ly, float& ox, float& oy) {
                ox = px + lx * cs - ly * sn;
                oy = py + lx * sn + ly * cs;
            };
            g_lastFxHighlight.valid = true;
            g_lastFxHighlight.slot = slot;
            g_lastFxHighlight.px = px;
            g_lastFxHighlight.py = py;
            xpt(-hw, 0.0f, g_lastFxHighlight.x0, g_lastFxHighlight.y0);
            xpt( hw, 0.0f, g_lastFxHighlight.x1, g_lastFxHighlight.y1);
            xpt( hw, -th,  g_lastFxHighlight.x2, g_lastFxHighlight.y2);
            xpt(-hw, -th,  g_lastFxHighlight.x3, g_lastFxHighlight.y3);
        }
    };

    // 0: Upper Right, 1: Upper Left, 2: Mid-Left, 3: Lower Right, 4: Lower Left
    drawT(0, 0.88f, 0.94f, 0.54f,   6.0f, 0.0f, 1.15f);
    drawT(1, 0.10f, 0.96f, 0.46f, -10.0f, 1.9f, 1.05f);
    drawT(2, 0.16f, 0.66f, 0.22f, -18.0f, 3.1f, 1.25f);
    drawT(3, 0.96f, 1.02f, 0.44f,  26.0f, 4.3f, 0.85f);
    drawT(4, 0.06f, 0.82f, 0.18f, -28.0f, 2.6f, 0.95f);
}

static void drawAvatarScene(const AvatarTexture& tex, const AnimState& a, const RigConfig& r,
                            int winW, int winH) {
    // Keep avatar size and position 100% constant when toggling the translucent HUD overlay on/off!
    bool hasActiveTents = g_sprites.hasTentacles && (r.tentacleScale > 0.01f);
    float padTop = 16.0f;
    float padBot = 6.0f;
    float availH = std::max(100.0f, (float)winH - padTop - padBot);
    float aspect = (float)tex.width / (float)std::max(1, tex.height);
    float drawH = availH * (hasActiveTents ? 0.92f : 1.0f);
    float drawW = drawH * aspect;
    float maxW = (float)winW * (hasActiveTents ? 0.76f : 0.94f);
    if (drawW > maxW) {
        drawW = maxW;
        drawH = drawW / aspect;
    }
    ViewportRect vp;
    vp.w = drawW;
    vp.h = drawH;
    vp.x0 = ((float)winW - drawW) * 0.5f;
    vp.y0 = (float)winH - drawH - padBot;

    // Layer 0: Animated Neon Heart Tentacles behind character!
    drawNeonTentacles(a, r, vp);

    // Optional Chaos Demon / Cozy glow behind avatar
    if (g_mood == 5) {
        float pulse = 0.55f + 0.25f * std::sin(a.time * 4.5f);
        drawSoftGlow(vp.x0 + vp.w * 0.50f, vp.y0 + vp.h * 0.44f,
                     vp.w * 0.46f, vp.h * 0.42f, 0.0f,
                     0.95f, 0.10f, 0.45f, 0.35f * pulse, 32);
    } else if (g_mood == 4) {
        drawSoftGlow(vp.x0 + vp.w * 0.50f, vp.y0 + vp.h * 0.46f,
                     vp.w * 0.44f, vp.h * 0.40f, 0.0f,
                     0.45f, 0.35f, 0.95f, 0.22f, 28);
    }

    // Layer 0.5: Static Seat Background (100% stationary — never moves when avatar sways or tilts! Configurable in /config)
    float seatPivotX = vp.x0 + vp.w * 0.50f;
    float seatPivotY = vp.y0 + vp.h * 0.68f;
    float seatDstX = seatPivotX + r.seatOffX * vp.w;
    float seatDstY = seatPivotY + r.seatOffY * vp.h;
    if (g_sprites.chairBg.id != 0) {
        drawFullLayerRigid(g_sprites.chairBg, vp,
                           seatPivotX, seatPivotY, seatDstX, seatDstY,
                           0.0f, r.seatScale, r.seatScale, 1.0f);
    }

    RigidRigPose pose = computeRigidPose(a, r, vp);

    auto drawBackHairLayer = [&]() {
        if (g_sprites.backHair.id == 0) return;
        if (g_sprites.hasRigidLayers &&
            g_sprites.backHair.width == g_sprites.bodyLayer.width &&
            g_sprites.backHair.height == g_sprites.bodyLayer.height) {
            float bhPivotX = vp.x0 + r.headPivotX * vp.w;
            float bhPivotY = vp.y0 + r.headPivotY * vp.h;
            float hm = g_freezeMotion.load() ? 0.0f : r.headMotion;
            float faceSpan = clampf(std::fabs(r.eyeRX - r.eyeLX), 0.045f, 0.22f);
            float bhAng = pose.headAngle + (a.swayX * 0.022f + std::sin(a.time * 1.8f) * 0.008f) * hm;
            float bhYawShift = -std::sin(pose.headYawRad) * vp.w * faceSpan * 0.58f;
            float bhPitchShift = std::sin(pose.headPitchRad) * vp.h * faceSpan * 0.28f;
            drawFullLayerRigid(g_sprites.backHair, vp,
                               bhPivotX, bhPivotY,
                               pose.neckWorldX + pose.headTx + bhYawShift, pose.neckWorldY + pose.headTy + bhPitchShift,
                               bhAng, pose.headScaleX, pose.headScaleY, 1.0f);
        } else {
            float bhW = vp.w * 0.72f * pose.bodyScaleX;
            float bhH = bhW * ((float)g_sprites.backHair.height / (float)std::max(1, g_sprites.backHair.width));
            float bhX = pose.neckWorldX - vp.w * 0.055f - a.yaw * vp.w * 0.022f + a.swayX * vp.w * 0.018f;
            float bhY = pose.neckWorldY - vp.h * 0.015f + a.pitch * vp.h * 0.012f + a.swayY * vp.h * 0.012f;
            float bhAng = pose.bodyAngle + a.roll * 0.08f + a.swayX * 0.045f + std::sin(a.time * 1.8f) * 0.014f;
            drawTexturedQuadRot(g_sprites.backHair, bhX, bhY, bhW, bhH, bhAng, 0.96f);
        }
    };

    auto drawBodyGroup = [&]() {
        if (g_sprites.hasRigidLayers) {
            if (g_sprites.bodyLayer.id != 0) {
                drawFullLayerRigid(g_sprites.bodyLayer, vp,
                                   pose.bodyPivotX, pose.bodyPivotY,
                                   pose.bodyPivotX + pose.bodyTx, pose.bodyPivotY + pose.bodyTy,
                                   pose.bodyAngle, pose.bodyScaleX, pose.bodyScaleY, 1.0f);
            }
            if (g_sprites.chairSeat.id != 0) {
                drawFullLayerRigid(g_sprites.chairSeat, vp,
                                   seatPivotX, seatPivotY, seatDstX, seatDstY,
                                   0.0f, r.seatScale, r.seatScale, 1.0f);
            }
            if (g_sprites.chairArm.id != 0) {
                drawFullLayerRigid(g_sprites.chairArm, vp,
                                   seatPivotX, seatPivotY, seatDstX, seatDstY,
                                   0.0f, r.seatScale, r.seatScale, 1.0f);
            }
        } else {
            float hm = g_freezeMotion.load() ? 0.0f : r.headMotion;
            float talkJump = g_freezeMotion.load() ? 0.0f : (-a.bounceY * vp.h * 0.018f * std::max(0.25f, r.bodyBounce));
            float pngAng = pose.bodyAngle + clampf(a.roll * 0.14f * hm, -0.22f, 0.22f);
            float pngTx = pose.bodyTx + a.yaw * clampf(r.headYaw, 0.0f, 2.0f) * vp.w * 0.010f * hm;
            drawFullLayerRigid(tex, vp,
                               pose.bodyPivotX, pose.bodyPivotY,
                               pose.bodyPivotX + pngTx, pose.bodyPivotY + talkJump,
                               pngAng, pose.bodyScaleX, pose.bodyScaleY, 1.0f);
        }
    };

    auto drawHeadGroup = [&]() {
        if (!g_sprites.hasRigidLayers) return;
        if (g_sprites.headLayer.id != 0) {
            drawHeadLayer25D(g_sprites.headLayer, vp, pose, r, 0.0f, 1.0f);
        }
        if (g_sprites.armL.id != 0) {
            const float handU = 0.4799f, handV = 0.2402f;
            const float elbowU = 0.4315f, elbowV = 0.3530f;
            float handSrcX = vp.x0 + handU * vp.w;
            float handSrcY = vp.y0 + handV * vp.h;
            float elbowSrcX = vp.x0 + elbowU * vp.w;
            float elbowSrcY = vp.y0 + elbowV * vp.h;
            Vec2 handDst = headUvToScreen(handU, handV, pose, r, vp, 0.0f);
            float elx = (elbowSrcX - pose.bodyPivotX) * pose.bodyScaleX;
            float ely = (elbowSrcY - pose.bodyPivotY) * pose.bodyScaleY;
            float bcs = std::cos(pose.bodyAngle), bsn = std::sin(pose.bodyAngle);
            Vec2 elbowDst = {
                pose.bodyPivotX + pose.bodyTx + elx * bcs - ely * bsn,
                pose.bodyPivotY + pose.bodyTy + elx * bsn + ely * bcs
            };
            float restAng = std::atan2(elbowSrcY - handSrcY, elbowSrcX - handSrcX);
            float curAng  = std::atan2(elbowDst.y - handDst.y, elbowDst.x - handDst.x);
            float armRot  = clampf(curAng - restAng, -0.25f, 0.25f);
            drawFullLayerRigid(g_sprites.armL, vp,
                               handSrcX, handSrcY,
                               handDst.x, handDst.y,
                               armRot, pose.bodyScaleX, pose.bodyScaleY, 1.0f);
        }
    };

    auto drawBlushLayer = [&]() {
        if (r.blushScale <= 0.01f) return;
        float blushAlpha = (g_mood.load() == 2) ? 0.72f : clampf((a.smile - 0.45f) * 0.65f, 0.0f, 0.45f);
        if (blushAlpha <= 0.02f) return;
        float faceRad = (r.faceAngleDeg * (float)M_PI / 180.0f) + pose.headAngle;
        Vec2 cl = headUvToScreen(r.cheekLX, r.cheekLY, pose, r, vp, 0.06f);
        Vec2 cr = headUvToScreen(r.cheekRX, r.cheekRY, pose, r, vp, 0.06f);
        if (g_sprites.blush.id != 0) {
            float bw = vp.w * 0.095f * pose.headScaleX * r.blushScale;
            float bh = vp.h * 0.044f * pose.headScaleY * r.blushScale;
            drawTexturedQuadRot(g_sprites.blush, cl.x, cl.y, bw, bh, faceRad, blushAlpha * 0.85f);
            drawTexturedQuadRot(g_sprites.blush, cr.x, cr.y, bw, bh, faceRad, blushAlpha * 0.85f);
        } else {
            drawSoftGlow(cl.x, cl.y, vp.w * 0.055f * r.blushScale, vp.h * 0.028f * r.blushScale, faceRad, 1.0f, 0.22f, 0.42f, blushAlpha, 18);
            drawSoftGlow(cr.x, cr.y, vp.w * 0.058f * r.blushScale, vp.h * 0.030f * r.blushScale, faceRad, 1.0f, 0.22f, 0.42f, blushAlpha, 18);
        }
    };

    // Draw all character layers in the user's configured back-to-front Z-order!
    auto order = parseLayerOrder(r.layerOrder);
    for (const auto& layerKey : order) {
        if (layerKey == "back_hair") {
            drawBackHairLayer();
        } else if (layerKey == "neck_filler") {
            if (g_sprites.hasRigidLayers && g_sprites.neckFiller.id != 0) {
                drawFullLayerRigid(g_sprites.neckFiller, vp,
                                   pose.bodyPivotX, pose.bodyPivotY,
                                   pose.bodyPivotX + pose.bodyTx, pose.bodyPivotY + pose.bodyTy,
                                   pose.bodyAngle, pose.bodyScaleX, pose.bodyScaleY, 1.0f);
            }
        } else if (layerKey == "body") {
            drawBodyGroup();
        } else if (layerKey == "head") {
            drawHeadGroup();
        } else if (layerKey == "props_overlay") {
            if (g_sprites.hasRigidLayers && g_sprites.propsOverlay.id != 0) {
                drawFullLayerRigid(g_sprites.propsOverlay, vp,
                                   pose.bodyPivotX, pose.bodyPivotY,
                                   pose.bodyPivotX + pose.bodyTx, pose.bodyPivotY + pose.bodyTy,
                                   pose.bodyAngle, pose.bodyScaleX, pose.bodyScaleY, 1.0f);
            }
        } else if (layerKey == "blush") {
            drawBlushLayer();
        } else if (layerKey == "eyes") {
            if (g_sprites.hasEyeSprites) {
                drawSpriteEyeRigid(true,  r.eyeLX, r.eyeLY, r.eyeLW, r.eyeLH, a.blinkL, a, r, vp, pose);
                drawSpriteEyeRigid(false, r.eyeRX, r.eyeRY, r.eyeRW, r.eyeRH, a.blinkR, a, r, vp, pose);
            }
        } else if (layerKey == "mouth") {
            if (g_sprites.hasMouthSprites) {
                drawSpriteMouthRigid(a, r, vp, pose);
            }
        } else if (layerKey == "eyebrows") {
            if (g_sprites.eyebrows.id != 0) {
                RigidRigPose browPose = pose;
                // Scale brow lift proportionally to this avatar's face span (natural subtle lift on both full-body & bust avatars)
                float faceSpan = clampf(std::fabs(r.eyeRX - r.eyeLX), 0.045f, 0.22f);
                browPose.headTy -= a.brow * vp.h * (faceSpan * 0.065f) * pose.headScaleY;
                drawHeadLayer25D(g_sprites.eyebrows, vp, browPose, r, 0.12f, 1.0f);
            }
        } else if (layerKey == "glasses") {
            if (g_sprites.glasses.id != 0) {
                drawHeadLayer25D(g_sprites.glasses, vp, pose, r, 0.28f, 1.0f);
            }
        } else if (layerKey == "bangs") {
            if (g_sprites.bangs.id != 0) {
                drawHeadLayer25D(g_sprites.bangs, vp, pose, r, 0.22f, 1.0f);
            }
        }
    }

    // Layer 7: Floating Expression Particles
    for (const auto& p : a.particles) {
        float t = p.life / p.maxLife;
        float alpha = smoothstep(0.0f, 0.2f, t) * (1.0f - smoothstep(0.65f, 1.0f, t));
        float px = vp.x0 + p.x * vp.w;
        float py = vp.y0 + p.y * vp.h;
        float sz = p.size * vp.w;
        if (p.kind == 0) drawHeart(px, py, sz, alpha * 0.85f);
        else if (p.kind == 1) drawSparkle(px, py, sz * 1.15f, alpha * 0.90f);
        else drawSoftGlow(px, py, sz * 0.7f, sz * 0.7f, 0.0f, 0.75f, 0.70f, 1.0f, alpha * 0.55f, 12);
    }

    // Live cyan highlight box + #1..#5 badge on top when selecting/editing an Individual FX Element in Config!
    if (g_lastFxHighlight.valid) {
        double rem = g_fxHighlightUntil.load() - nowSeconds();
        if (rem > 0.0) {
            float fade = clampf((float)(rem / 0.55), 0.0f, 1.0f);
            float pulse = 0.72f + 0.28f * std::sin(a.time * 10.0f);
            float al = fade * pulse;
            glLineWidth(2.2f);
            glColor4f(0.30f * al, 0.92f * al, 1.0f * al, al);
            glBegin(GL_LINE_LOOP);
            glVertex2f(g_lastFxHighlight.x0, g_lastFxHighlight.y0);
            glVertex2f(g_lastFxHighlight.x1, g_lastFxHighlight.y1);
            glVertex2f(g_lastFxHighlight.x2, g_lastFxHighlight.y2);
            glVertex2f(g_lastFxHighlight.x3, g_lastFxHighlight.y3);
            glEnd();
            glLineWidth(1.0f);

            // Anchor dot + crisp slot badge at midpoint
            float mx = (g_lastFxHighlight.x0 + g_lastFxHighlight.x1 + g_lastFxHighlight.x2 + g_lastFxHighlight.x3) * 0.25f;
            float my = (g_lastFxHighlight.y0 + g_lastFxHighlight.y1 + g_lastFxHighlight.y2 + g_lastFxHighlight.y3) * 0.25f;
            mx = clampf(mx, 28.0f, (float)winW - 92.0f);
            my = clampf(my, 24.0f, (float)winH - 24.0f);
            const char* slotTag[5] = {"#1 Up-R", "#2 Up-L", "#3 Mid-L", "#4 Low-R", "#5 Low-L"};
            drawRect(mx - 4.0f, my - 13.0f, 74.0f, 18.0f, 0.04f, 0.14f, 0.22f, 0.90f * fade);
            drawText(mx + 2.0f, my, slotTag[g_lastFxHighlight.slot], 0.40f, 0.96f, 1.0f, fade);
        }
    }
}

// ============================================================================
// Lightweight Native HUD (Zero extra font library!)
// ============================================================================

static GLuint g_fontBase = 0;

static void initHudFont(HDC hdc) {
    HFONT font = CreateFontA(-12, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                             ANSI_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS,
                             ANTIALIASED_QUALITY, FF_DONTCARE | DEFAULT_PITCH, "Consolas");
    HFONT old = (HFONT)SelectObject(hdc, font);
    g_fontBase = glGenLists(96);
    wglUseFontBitmapsA(hdc, 32, 96, g_fontBase);
    SelectObject(hdc, old);
    DeleteObject(font);
}

static void drawText(float x, float y, const char* txt, float r, float g, float b, float a) {
    if (!g_fontBase || !txt) return;
    glColor4f(r * a, g * a, b * a, a);
    glRasterPos2f(x, y);
    glPushAttrib(GL_LIST_BIT);
    glListBase(g_fontBase - 32);
    glCallLists((GLsizei)std::strlen(txt), GL_UNSIGNED_BYTE, txt);
    glPopAttrib();
}

static void drawRect(float x, float y, float w, float h, float r, float g, float b, float a) {
    glColor4f(r * a, g * a, b * a, a);
    glBegin(GL_QUADS);
    glVertex2f(x, y);
    glVertex2f(x + w, y);
    glVertex2f(x + w, y + h);
    glVertex2f(x, y + h);
    glEnd();
}

static float getProcessRamMB() {
    PROCESS_MEMORY_COUNTERS pmc = {};
    if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc))) {
        return (float)pmc.WorkingSetSize / (1024.0f * 1024.0f);
    }
    return 0.0f;
}

static void drawHud(int winW, int winH, float fps, float ramMB,
                    const AudioState& aud, const TrackerState& trk, double nowT) {
    // Top translucent bar
    drawRect(8, 8, (float)winW - 16, 76, 0.06f, 0.07f, 0.11f, 0.78f);

    char line1[256];
    const char* bgNames[] = {"Dark", "Transparent (OBS)", "Chroma Green"};
    const char* moodNames[] = {"", "Normal", "Happy/Blush", "Hyped", "Cozy", "Chaos"};
    std::snprintf(line1, sizeof(line1),
                  "LiteVTuber v%s  |  RAM: %.1f MB  |  %.0f FPS  |  BG: %s  |  Mood: %s",
                  APP_VERSION, ramMB, fps, bgNames[g_bgMode], moodNames[g_mood]);
    drawText(18, 26, line1, 0.96f, 0.96f, 1.0f);

    // Update notification pill on top-right of HUD bar when a newer release is available
    std::string updSt, updVer;
    {
        std::lock_guard<std::mutex> lk(g_updMtx);
        updSt = g_upd.status;
        updVer = g_upd.latestVersion;
    }
    if (updSt == "available" && !updVer.empty()) {
        char updBadge[96];
        std::snprintf(updBadge, sizeof(updBadge), "UPDATE v%s AVAILABLE [C]", updVer.c_str());
        float badgeW = (float)std::strlen(updBadge) * 6.8f + 16.0f;
        float badgeX = std::max(18.0f, (float)winW - badgeW - 18.0f);
        drawRect(badgeX, 13, badgeW, 19, 0.95f, 0.24f, 0.58f, 0.92f);
        drawText(badgeX + 8.0f, 26, updBadge, 1.0f, 1.0f, 1.0f);
    } else if ((updSt == "downloading" || updSt == "installing") && !updVer.empty()) {
        char updBadge[96];
        std::snprintf(updBadge, sizeof(updBadge), "UPDATING -> v%s...", updVer.c_str());
        float badgeW = (float)std::strlen(updBadge) * 6.8f + 16.0f;
        float badgeX = std::max(18.0f, (float)winW - badgeW - 18.0f);
        drawRect(badgeX, 13, badgeW, 19, 0.14f, 0.68f, 0.85f, 0.92f);
        drawText(badgeX + 8.0f, 26, updBadge, 1.0f, 1.0f, 1.0f);
    }

    char line2[256];
    std::string shortDev = aud.deviceName;
    if (shortDev.size() > 22) shortDev = shortDev.substr(0, 19) + "...";
    std::snprintf(line2, sizeof(line2),
                  "AUDIO: %s (%s) | VoiceFilter: %s | Gain: %.1fx",
                  aud.loopback ? "STREAM" : "MIC",
                  shortDev.c_str(),
                  aud.voiceFilter ? "ON" : "OFF",
                  g_audioGain.load());
    drawText(18, 46, line2, aud.loopback ? 0.45f : 0.40f, aud.loopback ? 0.92f : 0.98f, 0.95f);

    bool trkAlive = trk.connected && (nowT - trk.lastPacketTime) < 1.5;
    char line3[256];
    if (trkAlive) {
        std::snprintf(line3, sizeof(line3),
                      "FACE TRACKER: LIVE (%.0f fps)  |  Yaw: %+.0f  Pitch: %+.0f",
                      trk.trackerFps, trk.yaw * 30.0f, trk.pitch * 25.0f);
        drawText(18, 66, line3, 0.38f, 0.96f, 0.62f);
    } else {
        std::snprintf(line3, sizeof(line3),
                      "TRACKER: AUTO-ANIM  |  Webcam/Phone: open http://localhost:8765");
        drawText(18, 66, line3, 0.98f, 0.76f, 0.42f);
    }

    // Audio level meter bar along right edge of top bar
    float barW = std::min(140.0f, (float)winW * 0.22f);
    float barX = (float)winW - barW - 20.0f;
    drawRect(barX, 60, barW, 10, 0.16f, 0.17f, 0.24f, 0.95f);
    drawRect(barX, 60, barW * clampf(aud.level, 0.0f, 1.0f), 10, 1.0f, 0.34f, 0.66f, 0.98f);

    // Bottom compact hotkeys strip
    drawRect(8, (float)winH - 30, (float)winW - 16, 22, 0.06f, 0.07f, 0.11f, 0.72f);
    drawText(16, (float)winH - 14,
             "[Right-Click] Menu  [C] Config  [M] Audio  [1-5] Mood  [T] Back FX  [B] BG  [H] HUD",
             0.76f, 0.80f, 0.92f);
}

// ============================================================================
// Win32 Window & Main Loop
// ============================================================================

static void applyWindowTransparency(HWND hwnd, bool transparent) {
    MARGINS m = transparent ? MARGINS{-1, -1, -1, -1} : MARGINS{0, 0, 0, 0};
    DwmExtendFrameIntoClientArea(hwnd, &m);
}

static void applyAlwaysOnTop(HWND hwnd, bool onTop) {
    SetWindowPos(hwnd, onTop ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

enum MenuCmd {
    CMD_CONFIG = 2001, CMD_ADB, CMD_RECENTER,
    CMD_AUD_MIC, CMD_AUD_STREAM, CMD_VOICE_FILT,
    CMD_BG_DARK, CMD_BG_TRANS, CMD_BG_GREEN,
    CMD_MOOD_1, CMD_MOOD_2, CMD_MOOD_3, CMD_MOOD_4, CMD_MOOD_5,
    CMD_TENTACLES, CMD_HUD, CMD_TOPMOST, CMD_KEEP_MINIMIZE,
    CMD_SAVE, CMD_RELOAD, CMD_CHECK_UPDATE, CMD_EXIT
};

static void showContextMenu(HWND hwnd, int screenX, int screenY) {
    HMENU root = CreatePopupMenu();
    HMENU mAv  = CreatePopupMenu();
    HMENU mAud = CreatePopupMenu();
    HMENU mBg  = CreatePopupMenu();
    HMENU mMd  = CreatePopupMenu();

    auto avList = listAvailableAvatars();
    std::string curAv;
    { std::lock_guard<std::mutex> lk(g_rigMtx); curAv = g_activeAvatar; }
    for (size_t i = 0; i < avList.size() && i < 64; ++i) {
        std::wstring wname(avList[i].id.begin(), avList[i].id.end());
        AppendMenuW(mAv, MF_STRING | (avList[i].id == curAv ? MF_CHECKED : 0), 3000 + (UINT)i, wname.c_str());
    }

    bool lb = g_wantLoopback.load();
    AppendMenuW(mAud, MF_STRING | (!lb ? MF_CHECKED : 0), CMD_AUD_MIC, L"Microphone (Live Stream)");
    AppendMenuW(mAud, MF_STRING | ( lb ? MF_CHECKED : 0), CMD_AUD_STREAM, L"Desktop Loopback (Stream Audio)");
    AppendMenuW(mAud, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(mAud, MF_STRING | (g_voiceFilter.load() ? MF_CHECKED : 0), CMD_VOICE_FILT, L"Voice-Focus Filter (V)");

    int bg = g_bgMode.load();
    AppendMenuW(mBg, MF_STRING | (bg == 0 ? MF_CHECKED : 0), CMD_BG_DARK,  L"Dark Preview");
    AppendMenuW(mBg, MF_STRING | (bg == 1 ? MF_CHECKED : 0), CMD_BG_TRANS, L"Transparent (OBS Game Capture)");
    AppendMenuW(mBg, MF_STRING | (bg == 2 ? MF_CHECKED : 0), CMD_BG_GREEN, L"Chroma Green");

    int md = g_mood.load();
    const wchar_t* moodLabels[5] = { L"1  Normal", L"2  Happy / Blush", L"3  Hyped", L"4  Cozy", L"5  Chaos" };
    for (int i = 0; i < 5; ++i) {
        AppendMenuW(mMd, MF_STRING | (md == i + 1 ? MF_CHECKED : 0), CMD_MOOD_1 + i, moodLabels[i]);
    }

    AppendMenuW(root, MF_STRING, CMD_CONFIG, L"Open Live Config...\tC");
    AppendMenuW(root, MF_POPUP,  (UINT_PTR)mAv, L"Switch Avatar");
    AppendMenuW(root, MF_STRING, CMD_ADB, L"Connect Android USB");
    AppendMenuW(root, MF_STRING, CMD_RECENTER, L"Recenter Face Tracker");
    AppendMenuW(root, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(root, MF_POPUP, (UINT_PTR)mAud, L"Audio Source");
    AppendMenuW(root, MF_POPUP, (UINT_PTR)mBg,  L"Background");
    AppendMenuW(root, MF_POPUP, (UINT_PTR)mMd,  L"Mood Preset");
    AppendMenuW(root, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(root, MF_STRING | (g_showTentacles.load() ? MF_CHECKED : 0), CMD_TENTACLES, L"Show Animated Back FX\tT");
    AppendMenuW(root, MF_STRING | (g_showHud.load() ? MF_CHECKED : 0),       CMD_HUD,       L"Show HUD Overlay\tH");
    AppendMenuW(root, MF_STRING | (g_alwaysOnTop.load() ? MF_CHECKED : 0),       CMD_TOPMOST,       L"Always On Top");
    AppendMenuW(root, MF_STRING | (g_keepAliveMinimize.load() ? MF_CHECKED : 0), CMD_KEEP_MINIMIZE, L"Keep OBS Alive on Minimize");
    AppendMenuW(root, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(root, MF_STRING, CMD_SAVE,   L"Save Settings");
    AppendMenuW(root, MF_STRING, CMD_RELOAD, L"Reload Assets\tR");
    AppendMenuW(root, MF_STRING, CMD_CHECK_UPDATE, L"Check for Updates...");
    AppendMenuW(root, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(root, MF_STRING, CMD_EXIT,   L"Exit");

    SetForegroundWindow(hwnd);
    UINT cmd = TrackPopupMenu(root, TPM_RETURNCMD | TPM_RIGHTBUTTON, screenX, screenY, 0, hwnd, nullptr);
    DestroyMenu(root);

    switch (cmd) {
    case CMD_CONFIG:
        ShellExecuteA(nullptr, "open", "http://localhost:8765/config", nullptr, nullptr, SW_SHOWNORMAL);
        break;
    case CMD_ADB: {
        std::thread([hwnd]() {
            auto res = runAdbReverse();
            MessageBoxA(hwnd, res.second.c_str(), "LiteVTuber - Android USB",
                        res.first ? (MB_OK | MB_ICONINFORMATION) : (MB_OK | MB_ICONWARNING));
        }).detach();
        break;
    }
    case CMD_RECENTER: g_needRecenter.store(true); break;
    case CMD_AUD_MIC:
        if (g_wantLoopback.load()) { g_wantLoopback.store(false); g_audioReset.store(true); }
        break;
    case CMD_AUD_STREAM:
        if (!g_wantLoopback.load()) { g_wantLoopback.store(true); g_audioReset.store(true); }
        break;
    case CMD_VOICE_FILT: g_voiceFilter.store(!g_voiceFilter.load()); break;
    case CMD_BG_DARK:  g_bgMode.store(0); g_bgDirty.store(true); break;
    case CMD_BG_TRANS: g_bgMode.store(1); g_bgDirty.store(true); break;
    case CMD_BG_GREEN: g_bgMode.store(2); g_bgDirty.store(true); break;
    case CMD_MOOD_1: case CMD_MOOD_2: case CMD_MOOD_3: case CMD_MOOD_4: case CMD_MOOD_5:
        g_mood.store((int)(cmd - CMD_MOOD_1 + 1));
        break;
    case CMD_TENTACLES: toggleTentaclesSmart(); break;
    case CMD_HUD:       g_showHud.store(!g_showHud.load()); break;
    case CMD_TOPMOST:       g_alwaysOnTop.store(!g_alwaysOnTop.load()); g_topmostDirty.store(true); saveAppConfig(); break;
    case CMD_KEEP_MINIMIZE: g_keepAliveMinimize.store(!g_keepAliveMinimize.load()); saveAppConfig(); break;
    case CMD_SAVE:      saveRigConfig(getActiveRigCfgRel()); break;
    case CMD_RELOAD:    g_needReload.store(true); break;
    case CMD_CHECK_UPDATE:
        startUpdateCheckAsync(false);
        ShellExecuteA(nullptr, "open", "http://localhost:8765/config#updates", nullptr, nullptr, SW_SHOWNORMAL);
        break;
    case CMD_EXIT:      g_running.store(false); PostQuitMessage(0); break;
    default:
        if (cmd >= 3000 && cmd < 3000 + (UINT)avList.size()) {
            { std::lock_guard<std::mutex> lk(g_rigMtx); g_activeAvatar = avList[cmd - 3000].id; }
            saveAppConfig();
            g_needReload.store(true);
        }
        break;
    }
}

static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CLOSE:
    case WM_DESTROY:
        g_running.store(false);
        PostQuitMessage(0);
        return 0;
    case WM_SYSCOMMAND:
        if ((wp & 0xFFF0) == SC_MINIMIZE && g_keepAliveMinimize.load()) {
            // Keep OpenGL/DWM rendering alive at 60 FPS for OBS by sending behind other windows instead of minimizing!
            if (g_alwaysOnTop.load()) {
                g_alwaysOnTop.store(false);
                g_topmostDirty.store(true);
                saveAppConfig();
            }
            HWND target = GetWindow(hwnd, GW_HWNDNEXT);
            while (target) {
                if (target != hwnd && IsWindowVisible(target) && !IsIconic(target) &&
                    !(GetWindowLongW(target, GWL_EXSTYLE) & WS_EX_TOOLWINDOW) &&
                    GetWindowTextLengthW(target) > 0) {
                    break;
                }
                target = GetWindow(target, GW_HWNDNEXT);
            }
            SetWindowPos(hwnd, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
            if (target) SetForegroundWindow(target);
            return 0;
        }
        break;
    case WM_LBUTTONDOWN:
        ReleaseCapture();
        SendMessageW(hwnd, WM_NCLBUTTONDOWN, HTCAPTION, 0);
        return 0;
    case WM_RBUTTONUP: {
        POINT pt = { (short)LOWORD(lp), (short)HIWORD(lp) };
        ClientToScreen(hwnd, &pt);
        showContextMenu(hwnd, pt.x, pt.y);
        return 0;
    }
    case WM_HOTKEY:
        if (wp >= 101 && wp <= 105) {
            g_mood.store((int)(wp - 100));
        } else if (wp == 106) {
            toggleTentaclesSmart();
        }
        return 0;
    case WM_SIZE:
        if (wp != SIZE_MINIMIZED) {
            RECT wr;
            if (GetWindowRect(hwnd, &wr)) {
                g_winW.store(std::max(360, (int)(wr.right - wr.left)));
                g_winH.store(std::max(360, (int)(wr.bottom - wr.top)));
            }
        }
        return 0;
    case WM_KEYDOWN:
        switch (wp) {
        case 'M':
            g_wantLoopback.store(!g_wantLoopback.load());
            g_audioReset.store(true);
            break;
        case 'V':
            g_voiceFilter.store(!g_voiceFilter.load());
            break;
        case 'B':
            g_bgMode.store((g_bgMode.load() + 1) % 3);
            g_bgDirty.store(true);
            break;
        case 'C':
            ShellExecuteA(nullptr, "open", "http://localhost:8765/config", nullptr, nullptr, SW_SHOWNORMAL);
            break;
        case 'H':
            g_showHud.store(!g_showHud.load());
            break;
        case 'T':
            toggleTentaclesSmart();
            break;
        case '1': g_mood.store(1); break;
        case '2': g_mood.store(2); break;
        case '3': g_mood.store(3); break;
        case '4': g_mood.store(4); break;
        case '5': g_mood.store(5); break;
        case VK_UP:
            g_audioGain.store(clampf(g_audioGain.load() + 0.3f, 0.5f, 12.0f));
            break;
        case VK_DOWN:
            g_audioGain.store(clampf(g_audioGain.load() - 0.3f, 0.5f, 12.0f));
            break;
        case VK_SPACE:
            g_manualPulse = 0.95f;
            break;
        case 'R':
            g_needReload.store(true);
            break;
        }
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, LPWSTR lpCmdLine, int nCmdShow) {
    bool verifyMode = (lpCmdLine && std::wcsstr(lpCmdLine, L"--verify") != nullptr);

    // Single-instance guard: focus existing LiteVTuber window if accidentally launched twice
    HANDLE hSingleMutex = nullptr;
    if (!verifyMode) {
        hSingleMutex = CreateMutexW(nullptr, TRUE, L"Local\\LiteVTuber_SingleInstance");
        if (hSingleMutex && GetLastError() == ERROR_ALREADY_EXISTS) {
            HWND existing = FindWindowW(L"LiteVTuberWindow", nullptr);
            if (existing) {
                ShowWindow(existing, SW_RESTORE);
                SetForegroundWindow(existing);
            }
            CloseHandle(hSingleMutex);
            return 0;
        }
    }

    timeBeginPeriod(1);
    g_exeDir = getExeDir();
    loadAppConfig();
    loadRigConfig(getActiveRigCfgRel());

    // Initialize GDI+ briefly for PNG loading
    Gdiplus::GdiplusStartupInput gdipIn;
    ULONG_PTR gdipToken = 0;
    Gdiplus::GdiplusStartup(&gdipToken, &gdipIn, nullptr);

    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.style = CS_OWNDC | CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.hIcon = (HICON)LoadImageW(hInst, MAKEINTRESOURCEW(101), IMAGE_ICON, 0, 0, LR_DEFAULTSIZE | LR_SHARED);
    wc.hIconSm = (HICON)LoadImageW(hInst, MAKEINTRESOURCEW(101), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_SHARED);
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.lpszClassName = L"LiteVTuberWindow";
    RegisterClassExW(&wc);

    int initW = verifyMode ? 800 : g_winW.load();
    int initH = verifyMode ? 760 : g_winH.load();
    if (verifyMode) {
        g_bgMode.store(0);
        g_showHud.store(true);
    }
    HWND hwnd = CreateWindowExW(
        0, wc.lpszClassName, L"LiteVTuber",
        WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, initW, initH,
        nullptr, nullptr, hInst, nullptr);
    g_mainHwnd = hwnd;

    if (!verifyMode) {
        if (g_bgMode.load() == 1) applyWindowTransparency(hwnd, true);
        if (g_alwaysOnTop.load()) applyAlwaysOnTop(hwnd, true);
        // Global in-game hotkeys: Ctrl+Alt+1..5 (Moods) and Ctrl+Alt+T (Toggle Tentacles)
        for (int m = 1; m <= 5; ++m) {
            RegisterHotKey(hwnd, 100 + m, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, '0' + m);
        }
        RegisterHotKey(hwnd, 106, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, 'T');
    }

    HDC hdc = GetDC(hwnd);
    PIXELFORMATDESCRIPTOR pfd = {};
    pfd.nSize = sizeof(pfd);
    pfd.nVersion = 1;
    pfd.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
    pfd.iPixelType = PFD_TYPE_RGBA;
    pfd.cColorBits = 32;
    pfd.cAlphaBits = 8;
    int pf = ChoosePixelFormat(hdc, &pfd);
    SetPixelFormat(hdc, pf, &pfd);

    HGLRC hglrc = wglCreateContext(hdc);
    wglMakeCurrent(hdc, hglrc);

    initHudFont(hdc);

    AvatarTexture avatar;
    auto reloadAvatarAssets = [&]() {
        loadSpritePack(g_sprites);
        if (!g_sprites.hasRigidLayers) {
            std::string avPath;
            { std::lock_guard<std::mutex> lk(g_rigMtx); avPath = g_rig.avatarPath; }
            loadAvatarTexture(avPath, avatar, true);
        } else {
            // Modular avatars don't draw avatar.png — skip uploading it to save ~6-12 MB RAM!
            if (avatar.id) { glDeleteTextures(1, &avatar.id); avatar.id = 0; }
            const AvatarTexture& ref = (g_sprites.bodyLayer.id != 0) ? g_sprites.bodyLayer : g_sprites.headLayer;
            avatar.width = ref.width;
            avatar.height = ref.height;
        }
        _heapmin();
    };
    reloadAvatarAssets();

    ShowWindow(hwnd, nCmdShow);
    UpdateWindow(hwnd);

    // Start low-overhead audio & Android WebSocket threads
    std::thread audioThread(audioThreadProc);
    std::thread serverThread(serverThreadProc);

    // Silent background update check (3s after launch, only if update_repo is configured)
    if (!verifyMode) {
        std::string configuredRepo;
        { std::lock_guard<std::mutex> lk(g_updMtx); configuredRepo = g_upd.repo; }
        if (!configuredRepo.empty()) {
            std::thread([]() {
                for (int i = 0; i < 30 && g_running.load(); ++i) Sleep(100);
                if (g_running.load()) startUpdateCheckAsync(true);
            }).detach();
        }
    }

    AnimState anim;
    double lastTime = nowSeconds();
    double statTimer = lastTime;
    int frameCounter = 0;
    float curFps = 60.0f;
    float curRamMB = getProcessRamMB();

    MSG msg;
    while (g_running.load()) {
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) g_running.store(false);
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (!g_running.load()) break;

        if (g_bgDirty.exchange(false)) {
            applyWindowTransparency(hwnd, g_bgMode.load() == 1);
        }
        if (g_topmostDirty.exchange(false)) {
            applyAlwaysOnTop(hwnd, g_alwaysOnTop.load());
        }

        if (g_needReload.exchange(false)) {
            loadRigConfig(getActiveRigCfgRel());
            reloadAvatarAssets();
            g_needSeatReload.store(false);
            g_needTentacleReload.store(false);
        } else {
            if (g_needSeatReload.exchange(false)) {
                std::string curSeat;
                { std::lock_guard<std::mutex> lk(g_rigMtx); curSeat = g_rig.seat; }
                loadSeatTextures(g_sprites, curSeat);
                _heapmin();
            }
            if (g_needTentacleReload.exchange(false)) {
                std::string curTentColor;
                float curTentScale = 0.0f;
                { std::lock_guard<std::mutex> lk(g_rigMtx); curTentColor = g_rig.tentacleColor; curTentScale = g_rig.tentacleScale; }
                loadTentacleTextures(g_sprites, curTentColor, g_showTentacles.load() && curTentScale > 0.01f);
                _heapmin();
            }
        }

        double tNow = nowSeconds();
        float dt = clampf((float)(tNow - lastTime), 0.001f, 0.05f);
        lastTime = tNow;

        AudioState audSnap;
        { std::lock_guard<std::mutex> lk(g_audioMtx); audSnap = g_audio; }
        TrackerState trkSnap;
        { std::lock_guard<std::mutex> lk(g_trackMtx); trkSnap = g_track; }
        RigConfig rigSnap;
        { std::lock_guard<std::mutex> lk(g_rigMtx); rigSnap = g_rig; }

        // Lazily load/unload Back FX GPU textures when toggled ON/OFF to keep RAM minimal when unused
        bool wantFxNow = g_showTentacles.load() && (rigSnap.tentacleScale > 0.01f);
        if (wantFxNow != g_sprites.hasTentacles) {
            bool anySlotActive = false;
            { std::lock_guard<std::mutex> lk(g_rigMtx); for (int s = 0; s < 5; ++s) anySlotActive |= g_fxSlots[s].active; }
            if (wantFxNow ? anySlotActive : g_sprites.hasTentacles) {
                loadTentacleTextures(g_sprites, rigSnap.tentacleColor, wantFxNow);
                _heapmin();
            }
        }

        updateAnim(anim, dt, audSnap, trkSnap, rigSnap, tNow);

        RECT rc;
        GetClientRect(hwnd, &rc);
        int winW = std::max(1, (int)(rc.right - rc.left));
        int winH = std::max(1, (int)(rc.bottom - rc.top));

        glViewport(0, 0, winW, winH);
        glMatrixMode(GL_PROJECTION);
        glLoadIdentity();
        glOrtho(0.0, (double)winW, (double)winH, 0.0, -1.0, 1.0);
        glMatrixMode(GL_MODELVIEW);
        glLoadIdentity();

        int bgm = g_bgMode.load();
        if (bgm == 0) glClearColor(0.09f, 0.095f, 0.14f, 1.0f);
        else if (bgm == 1) glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
        else glClearColor(0.0f, 1.0f, 0.0f, 1.0f);

        glClear(GL_COLOR_BUFFER_BIT);
        glEnable(GL_BLEND);
        // True Premultiplied Porter-Duff Source-Over:
        // out.rgb = src.rgb + dst.rgb*(1 - src.a), out.a = src.a + dst.a*(1 - src.a)
        // Guarantees overlapping semi-transparent sprites NEVER punch alpha holes through opaque layers on transparent OBS!
        glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);

        if (avatar.id != 0 || g_sprites.hasRigidLayers) {
            drawAvatarScene(avatar, anim, rigSnap, winW, winH);
        }

        if (g_showHud.load()) {
            drawHud(winW, winH, curFps, curRamMB, audSnap, trkSnap, tNow);
        }

        if (verifyMode) {
            static int vFrame = 0;
            vFrame++;
            if (vFrame <= 20) {
                g_mood = 1; // Normal wide eyes + Fanged Grin talking!
                std::lock_guard<std::mutex> lk(g_trackMtx);
                g_track.connected = true; g_track.lastPacketTime = tNow; g_track.trackerFps = 45.0f;
                g_track.yaw = 0.30f; g_track.pitch = -0.08f; g_track.roll = 0.22f;
                g_track.blinkL = 0.0f; g_track.blinkR = 0.0f; g_track.jaw = 0.95f; g_track.smile = 0.4f;
            } else if (vFrame == 21) {
                saveBackbufferBMP("verify_open.bmp", winW, winH);
            } else if (vFrame <= 45) {
                g_mood = 2; // Happy/Blush + smiling ^ ^ eyes + cat :3 mouth!
                std::lock_guard<std::mutex> lk(g_trackMtx);
                g_track.connected = true; g_track.lastPacketTime = tNow; g_track.trackerFps = 45.0f;
                g_track.yaw = -0.22f; g_track.pitch = 0.08f; g_track.roll = -0.22f;
                g_track.blinkL = 0.95f; g_track.blinkR = 0.95f; g_track.jaw = 0.0f; g_track.smile = 0.9f;
            } else if (vFrame == 46) {
                saveBackbufferBMP("verify_blink.bmp", winW, winH);
            } else if (vFrame <= 70) {
                g_mood = 5; // Chaos Demon + Smug half-lid eyes + Blep :P!
                std::lock_guard<std::mutex> lk(g_trackMtx);
                g_track.connected = true; g_track.lastPacketTime = tNow; g_track.trackerFps = 45.0f;
                g_track.yaw = 0.20f; g_track.pitch = 0.06f; g_track.roll = 0.15f;
                g_track.blinkL = 0.0f; g_track.blinkR = 0.85f; g_track.jaw = 0.0f; g_track.smile = 0.2f; // WINK!
            } else if (vFrame == 71) {
                saveBackbufferBMP("verify_chaos.bmp", winW, winH);
                g_bgMode.store(1); g_showHud.store(false); g_mood.store(1);
            } else if (vFrame == 75) {
                std::vector<uint8_t> rgba((size_t)winW * winH * 4);
                glPixelStorei(GL_PACK_ALIGNMENT, 1);
                glReadPixels(0, 0, winW, winH, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
                std::ofstream rf("verify_trans.raw", std::ios::binary);
                int32_t hdr[2] = {winW, winH};
                rf.write((const char*)hdr, 8);
                rf.write((const char*)rgba.data(), rgba.size());
                g_running.store(false);
            }
        }

        SwapBuffers(hdc);

        frameCounter++;
        if (tNow - statTimer >= 0.5) {
            curFps = (float)(frameCounter / (tNow - statTimer));
            curRamMB = getProcessRamMB();
            frameCounter = 0;
            statTimer = tNow;
        }

        // Cap cleanly at ~60 fps to keep CPU/GPU near zero on low-spec laptops
        double elapsed = nowSeconds() - tNow;
        if (elapsed < 0.0155) {
            Sleep((DWORD)((0.0155 - elapsed) * 1000.0));
        }
    }

    g_running.store(false);
    if (!verifyMode) saveAppConfig();
    if (audioThread.joinable()) audioThread.join();
    if (serverThread.joinable()) serverThread.join();

    if (g_fontBase) glDeleteLists(g_fontBase, 96);
    if (avatar.id) glDeleteTextures(1, &avatar.id);
    freeSpritePack(g_sprites);
    wglMakeCurrent(nullptr, nullptr);
    wglDeleteContext(hglrc);
    if (!verifyMode) {
        for (int id = 101; id <= 106; ++id) UnregisterHotKey(hwnd, id);
    }
    ReleaseDC(hwnd, hdc);
    DestroyWindow(hwnd);
    Gdiplus::GdiplusShutdown(gdipToken);
    timeEndPeriod(1);
    if (hSingleMutex) CloseHandle(hSingleMutex);
    return 0;
}
