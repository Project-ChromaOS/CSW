// \Device\DeviceApi\CMApi: Windows 10/11 Configuration Manager (cfgmgr32 / SetupAPI / Device Manager)
// kernel-mode PnP device tree and property provider for ChromaOS Subsystem for Windows (CSW).
//
// Exposes the real ChromaOS hardware (Adreno 830 GPU, Snapdragon/ARM64 CPU cores, built-in display,
// PipeWire audio, virtual network, dual-cell battery, storage, Wayland keyboard/pointer) to
// devmgmt.msc, SetupDi*, cfgmgr32, CPU-Z, dxdiag, and Windows system tools.
#include "cmapi.hpp"

#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include "../boot.hpp"
#include "../log.hpp"
#include "../object.hpp"
#include "../registry.hpp"
#include "../vm.hpp"

namespace pn {

namespace {

struct Guid {
    u32 d1;
    u16 d2, d3;
    u8 d4[8];
    bool operator==(const Guid& o) const { return std::memcmp(this, &o, sizeof(Guid)) == 0; }
};
static_assert(sizeof(Guid) == 16);

struct DevPropKey {
    Guid fmtid;
    u32 pid;
    bool operator==(const DevPropKey& o) const { return pid == o.pid && fmtid == o.fmtid; }
};
static_assert(sizeof(DevPropKey) == 20);

// Standard Windows Setup Class GUIDs
constexpr Guid kClsComputer  = {0x4d36e966, 0xe325, 0x11ce, {0xbf,0xc1,0x08,0x00,0x2b,0xe1,0x03,0x18}};
constexpr Guid kClsDisplay   = {0x4d36e968, 0xe325, 0x11ce, {0xbf,0xc1,0x08,0x00,0x2b,0xe1,0x03,0x18}};
constexpr Guid kClsMonitor   = {0x4d36e96e, 0xe325, 0x11ce, {0xbf,0xc1,0x08,0x00,0x2b,0xe1,0x03,0x18}};
constexpr Guid kClsProcessor = {0x50127dc3, 0x0f36, 0x415e, {0xa6,0xcc,0x4c,0xb3,0xbe,0x91,0x0b,0x65}};
constexpr Guid kClsMedia     = {0x4d36e96c, 0xe325, 0x11ce, {0xbf,0xc1,0x08,0x00,0x2b,0xe1,0x03,0x18}};
constexpr Guid kClsNet       = {0x4d36e972, 0xe325, 0x11ce, {0xbf,0xc1,0x08,0x00,0x2b,0xe1,0x03,0x18}};
constexpr Guid kClsBattery   = {0x72631e54, 0x78a4, 0x11d0, {0xbc,0xf7,0x00,0xaa,0x00,0xb7,0xb3,0x2a}};
constexpr Guid kClsDisk      = {0x4d36e967, 0xe325, 0x11ce, {0xbf,0xc1,0x08,0x00,0x2b,0xe1,0x03,0x18}};
constexpr Guid kClsKeyboard  = {0x4d36e96b, 0xe325, 0x11ce, {0xbf,0xc1,0x08,0x00,0x2b,0xe1,0x03,0x18}};
constexpr Guid kClsMouse     = {0x4d36e96f, 0xe325, 0x11ce, {0xbf,0xc1,0x08,0x00,0x2b,0xe1,0x03,0x18}};
constexpr Guid kClsSystem    = {0x4d36e97d, 0xe325, 0x11ce, {0xbf,0xc1,0x08,0x00,0x2b,0xe1,0x03,0x18}};

// Standard Device Interface Class GUIDs
constexpr Guid kIntfDisplayAdapter = {0x5b45201d, 0xf2f2, 0x4f3b, {0x85,0xbb,0x30,0xff,0x1f,0x95,0x35,0x99}};
constexpr Guid kIntfDisplayArrival = {0x1ca05180, 0xa699, 0x450a, {0x9a,0x0c,0xde,0x4f,0xbe,0x3d,0xdd,0x89}};
constexpr Guid kIntfMonitor        = {0xe6f07b5f, 0xee97, 0x4a90, {0xb0,0x76,0x33,0xf5,0x7b,0xf4,0xea,0xa7}};
constexpr Guid kIntfDisk           = {0x53f56307, 0xb6bf, 0x11d0, {0x94,0xf2,0x00,0xa0,0xc9,0x1e,0xfb,0x8b}};

// Standard DEVPKEY format GUIDs
constexpr Guid kFmtDevice    = {0xa45c254e, 0xdf1c, 0x4efd, {0x80,0x20,0x67,0xd1,0x46,0xa8,0x50,0xe0}};
constexpr Guid kFmtInstance  = {0x78c34fc8, 0x104a, 0x4aca, {0x9e,0xa4,0x52,0x4d,0x52,0x99,0x6e,0x57}};
constexpr Guid kFmtDevRel    = {0x4340a6c5, 0x93fa, 0x4706, {0x97,0x2c,0x7b,0x64,0x80,0x08,0xa5,0xa7}};
constexpr Guid kFmtPresent   = {0x540b947e, 0x8b40, 0x45bc, {0xa8,0xa2,0x6a,0x0b,0x89,0x4c,0xbd,0xa2}};
constexpr Guid kFmtClass     = {0x259abffc, 0x50a7, 0x47ce, {0xaf,0x08,0x68,0xc9,0xa7,0xd7,0x33,0x66}};
constexpr Guid kFmtClassProp = {0x4321918b, 0xf69e, 0x470d, {0xa5,0xde,0x4d,0x88,0xc7,0x5a,0xd2,0x4b}};
constexpr Guid kFmtDriver    = {0xa8b865dd, 0x2e3d, 0x4094, {0xad,0x97,0xe5,0x93,0xa7,0x0c,0x75,0xd6}};
constexpr Guid kFmtInterface = {0x026e516e, 0xb814, 0x414b, {0x83,0xcd,0x85,0x6d,0x6f,0xef,0x48,0x22}};
constexpr Guid kFmtIntfClass = {0x14c83a99, 0x0b3f, 0x44b7, {0xbe,0x4c,0xa1,0x78,0xd3,0x99,0x05,0x64}};
constexpr Guid kFmtName      = {0xb725f130, 0x47ef, 0x101a, {0xa5,0xf1,0x02,0x60,0x8c,0x9e,0xeb,0xac}};
constexpr Guid kFmtGpu       = {0x60b193cb, 0x5276, 0x4d0f, {0x96,0xfc,0xf1,0x73,0xab,0xad,0x3e,0xc6}};

// DEVPROP_TYPE_* constants
constexpr u32 kPropUint32     = 0x00000007;
constexpr u32 kPropUint64     = 0x00000009;
constexpr u32 kPropGuid       = 0x0000000D;
constexpr u32 kPropFileTime   = 0x00000010;
constexpr u32 kPropBoolean    = 0x00000011;
constexpr u32 kPropString     = 0x00000012;
constexpr u32 kPropStringList = 0x00002012;

// DevNode status flags: DN_ROOT_ENUMERATED | DN_DRIVER_LOADED | DN_ENUM_LOADED | DN_STARTED | DN_DISABLEABLE
constexpr u32 kDnRootStatus   = 0x0180000B;
constexpr u32 kDnNormalStatus = 0x0180200A;

struct DeviceInterface {
    Guid cls;
    std::u16string link;
    std::u16string dev_id;
};

struct DevClass {
    Guid guid;
    std::u16string guid_str;
    std::u16string class_name;
    std::u16string display_name;
    std::u16string icon_path;
};

struct DevNode {
    std::u16string id;
    std::u16string parent;
    std::vector<std::u16string> children;
    std::u16string desc;
    std::u16string friendly_name;
    std::u16string mfg;
    std::u16string cls_name;
    Guid cls_guid;
    std::u16string cls_guid_str;
    std::u16string enumerator;
    std::u16string service;
    std::u16string driver_key;   // e.g. "{4d36e968-...}\0000"
    std::u16string location;
    std::u16string pdo_name;
    std::vector<std::u16string> hw_ids;
    std::vector<std::u16string> compat_ids;
    std::u16string driver_ver;
    std::u16string driver_prov;
    u32 status = kDnNormalStatus;
};

struct PnPState {
    std::vector<DevClass> classes;
    std::vector<DevNode> nodes;
    std::vector<DeviceInterface> interfaces;
};

std::u16string guid_to_u16(const Guid& g) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "{%08x-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x}",
                  g.d1, g.d2, g.d3, g.d4[0], g.d4[1], g.d4[2], g.d4[3], g.d4[4], g.d4[5], g.d4[6], g.d4[7]);
    return widen(buf);
}

std::u16string read_guest_u16(u64 ptr, u32 byte_len) {
    if (!ptr || byte_len < 2) return {};
    size_t chars = byte_len / 2;
    const char16_t* p = gp<const char16_t>(ptr);
    if (!p) return {};
    while (chars > 0 && p[chars - 1] == 0) --chars;
    return std::u16string(p, chars);
}

bool ieq_u16(std::u16string_view a, std::u16string_view b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        char16_t ca = a[i], cb = b[i];
        if (ca >= u'a' && ca <= u'z') ca -= 32;
        if (cb >= u'a' && cb <= u'z') cb -= 32;
        if (ca != cb) return false;
    }
    return true;
}

std::vector<u8> encode_u16(std::u16string_view s) {
    std::vector<u8> out((s.size() + 1) * 2, 0);
    if (!s.empty()) std::memcpy(out.data(), s.data(), s.size() * 2);
    return out;
}

std::vector<u8> encode_multi_u16(const std::vector<std::u16string>& list) {
    size_t chars = 1;  // final double-NUL
    for (const auto& s : list) chars += s.size() + 1;
    std::vector<u8> out(chars * 2, 0);
    size_t pos = 0;
    for (const auto& s : list) {
        if (!s.empty()) std::memcpy(out.data() + pos * 2, s.data(), s.size() * 2);
        pos += s.size() + 1;
    }
    return out;
}

std::vector<u8> encode_u32(u32 v) {
    std::vector<u8> out(4);
    std::memcpy(out.data(), &v, 4);
    return out;
}

std::vector<u8> encode_u64(u64 v) {
    std::vector<u8> out(8);
    std::memcpy(out.data(), &v, 8);
    return out;
}

std::vector<u8> encode_guid(const Guid& g) {
    std::vector<u8> out(16);
    std::memcpy(out.data(), &g, 16);
    return out;
}

std::vector<u8> encode_bool(bool b) {
    return {static_cast<u8>(b ? 0xFF : 0x00)};  // DEVPROP_TRUE = -1 (0xFF), DEVPROP_FALSE = 0
}

std::string read_dt_string(const char* path) {
    FILE* f = std::fopen(path, "rb");
    if (!f) return {};
    char buf[512] = {};
    size_t n = std::fread(buf, 1, sizeof(buf) - 1, f);
    std::fclose(f);
    for (size_t i = 0; i < n; ++i)
        if (buf[i] == '\0') buf[i] = ' ';
    while (n > 0 && (buf[n - 1] == ' ' || buf[n - 1] == '\n' || buf[n - 1] == '\r')) --n;
    return std::string(buf, n);
}

const PnPState& pnp_state() {
    static const PnPState st = [] {
        PnPState s;
        const std::string compat = read_dt_string("/proc/device-tree/compatible");
        const bool is_sm8750 = compat.find("sm8750") != std::string::npos || compat.find("qcom,sun") != std::string::npos;
        const bool is_qcom = is_sm8750 || compat.find("qcom,") != std::string::npos;
        const std::u16string gpu_name = is_sm8750 ? u"Qualcomm(R) Adreno(TM) 830 GPU"
                                                  : is_qcom ? u"Qualcomm(R) Adreno(TM) GPU (ChromaVK)"
                                                            : u"ChromaVK Vulkan GPU";
        const std::u16string cpu_name = is_sm8750 ? u"Qualcomm(R) Snapdragon(TM) 8 Elite (Oryon)"
                                                  : is_qcom ? u"Qualcomm(R) Snapdragon(TM) ARM64 Processor"
                                                            : u"ChromaOS ARM64 Processor";
        const std::u16string gpu_mfg = is_qcom ? u"Qualcomm Incorporated" : u"Project ChromaOS";

        const bool zh = g_config.lcid == 0x804;
        auto add_class = [&](const Guid& g, const char16_t* name, const char16_t* disp, const char16_t* icon) {
            s.classes.push_back({g, guid_to_u16(g), name, disp, icon});
        };
        add_class(kClsComputer,  u"Computer",  zh ? u"计算机"                 : u"Computer",                        u"%SystemRoot%\\System32\\setupapi.dll,-27");
        add_class(kClsDisplay,   u"Display",   zh ? u"显示适配器"             : u"Display adapters",                u"%SystemRoot%\\System32\\Display.dll,-1");
        add_class(kClsMonitor,   u"Monitor",   zh ? u"监视器"                 : u"Monitors",                        u"%SystemRoot%\\System32\\setupapi.dll,-1");
        add_class(kClsProcessor, u"Processor", zh ? u"处理器"                 : u"Processors",                      u"%SystemRoot%\\System32\\setupapi.dll,-18");
        add_class(kClsMedia,     u"MEDIA",     zh ? u"声音、视频和游戏控制器" : u"Sound, video and game controllers", u"%SystemRoot%\\System32\\mmsys.cpl,-3004");
        add_class(kClsNet,       u"Net",       zh ? u"网络适配器"             : u"Network adapters",                u"%SystemRoot%\\System32\\setupapi.dll,-5");
        add_class(kClsBattery,   u"Battery",   zh ? u"电池"                   : u"Batteries",                       u"%SystemRoot%\\System32\\batt.dll,-2");
        add_class(kClsDisk,      u"DiskDrive", zh ? u"磁盘驱动器"             : u"Disk drives",                     u"%SystemRoot%\\System32\\setupapi.dll,-53");
        add_class(kClsKeyboard,  u"Keyboard",  zh ? u"键盘"                   : u"Keyboards",                       u"%SystemRoot%\\System32\\setupapi.dll,-3");
        add_class(kClsMouse,     u"Mouse",     zh ? u"鼠标和其他指针设备"     : u"Mice and other pointing devices", u"%SystemRoot%\\System32\\setupapi.dll,-2");
        add_class(kClsSystem,    u"System",    zh ? u"系统设备"               : u"System devices",                  u"%SystemRoot%\\System32\\setupapi.dll,-27");

        auto add_node = [&](DevNode n) {
            n.cls_guid_str = guid_to_u16(n.cls_guid);
            if (n.friendly_name.empty()) n.friendly_name = n.desc;
            if (!n.parent.empty()) {
                for (auto& p : s.nodes) {
                    if (ieq_u16(p.id, n.parent)) {
                        p.children.push_back(n.id);
                        break;
                    }
                }
            }
            s.nodes.push_back(std::move(n));
        };

        // 0. Root device node
        DevNode root;
        root.id = u"HTREE\\ROOT\\0";
        root.desc = u"Root Device";
        root.mfg = u"Project ChromaOS";
        root.cls_name = u"System";
        root.cls_guid = kClsSystem;
        root.enumerator = u"HTREE";
        root.status = kDnRootStatus;
        add_node(std::move(root));

        // 1. Computer (ACPI ARM64-based PC)
        {
            DevNode n;
            n.id = u"ROOT\\ACPI_HAL\\0000";
            n.parent = u"HTREE\\ROOT\\0";
            n.desc = u"ACPI ARM64-based PC";
            n.mfg = u"(Standard computers)";
            n.cls_name = u"Computer";
            n.cls_guid = kClsComputer;
            n.enumerator = u"ROOT";
            n.service = u"acpi";
            n.driver_key = guid_to_u16(kClsComputer) + u"\\0000";
            n.pdo_name = u"\\Device\\00000001";
            n.hw_ids = {u"arm64_acpi"};
            n.driver_ver = u"10.0.26300.10251";
            n.driver_prov = u"Microsoft";
            add_node(std::move(n));
        }

        // 2. Display adapter: Qualcomm Adreno 830 GPU (ChromaVK Vulkan 1.4)
        {
            DevNode n;
            n.id = u"ACPI\\VEN_QCOM&DEV_F18F\\0";
            n.parent = u"ROOT\\ACPI_HAL\\0000";
            n.desc = gpu_name;
            n.friendly_name = gpu_name;
            n.mfg = gpu_mfg;
            n.cls_name = u"Display";
            n.cls_guid = kClsDisplay;
            n.enumerator = u"ACPI";
            n.service = u"QCDX";
            n.driver_key = guid_to_u16(kClsDisplay) + u"\\0000";
            n.location = u"ChromaVK Vulkan 1.4";
            n.pdo_name = u"\\Device\\00000002";
            n.hw_ids = {u"ACPI\\VEN_QCOM&DEV_F18F", u"ACPI\\QCOMF18F", u"*QCOMF18F"};
            n.compat_ids = {u"ACPI\\VEN_QCOM&DEV_F18F&SUBSYS_QCOM0000"};
            n.driver_ver = u"32.0.141.366";
            n.driver_prov = gpu_mfg;
            add_node(std::move(n));

            s.interfaces.push_back({kIntfDisplayAdapter,
                                    u"\\\\?\\ACPI#VEN_QCOM&DEV_F18F#0#" + guid_to_u16(kIntfDisplayAdapter),
                                    u"ACPI\\VEN_QCOM&DEV_F18F\\0"});
            s.interfaces.push_back({kIntfDisplayArrival,
                                    u"\\\\?\\ACPI#VEN_QCOM&DEV_F18F#0#" + guid_to_u16(kIntfDisplayArrival),
                                    u"ACPI\\VEN_QCOM&DEV_F18F\\0"});
        }

        // 3. Built-in Monitor (child of GPU)
        {
            DevNode n;
            n.id = u"DISPLAY\\CHROMA01\\0";
            n.parent = u"ACPI\\VEN_QCOM&DEV_F18F\\0";
            n.desc = u"ChromaOS Built-in Display";
            n.mfg = u"Project ChromaOS";
            n.cls_name = u"Monitor";
            n.cls_guid = kClsMonitor;
            n.enumerator = u"DISPLAY";
            n.service = u"monitor";
            n.driver_key = guid_to_u16(kClsMonitor) + u"\\0000";
            n.pdo_name = u"\\Device\\00000003";
            n.hw_ids = {u"MONITOR\\CHROMA01"};
            n.compat_ids = {u"*PNP09FF"};
            n.driver_ver = u"10.0.26300.10251";
            n.driver_prov = u"Project ChromaOS";
            add_node(std::move(n));

            s.interfaces.push_back({kIntfMonitor,
                                    u"\\\\?\\DISPLAY#CHROMA01#0#" + guid_to_u16(kIntfMonitor),
                                    u"DISPLAY\\CHROMA01\\0"});
        }

        // 4. Real CPU cores from sysconf(_SC_NPROCESSORS_CONF)
        long ncpu = sysconf(_SC_NPROCESSORS_CONF);
        if (ncpu < 1) ncpu = 1;
        if (ncpu > 64) ncpu = 64;
        for (long i = 0; i < ncpu; ++i) {
            DevNode n;
            n.id = u"ACPI\\QCOM0000\\" + widen(std::to_string(i));
            n.parent = u"ROOT\\ACPI_HAL\\0000";
            n.desc = cpu_name;
            n.friendly_name = cpu_name;
            n.mfg = gpu_mfg;
            n.cls_name = u"Processor";
            n.cls_guid = kClsProcessor;
            n.enumerator = u"ACPI";
            n.service = u"arm64proc";
            n.driver_key = guid_to_u16(kClsProcessor) + u"\\0000";
            n.pdo_name = u"\\Device\\0000001" + widen(std::to_string(i));
            n.hw_ids = {u"ACPI\\QCOM0000", u"*QCOM0000"};
            n.driver_ver = u"10.0.26300.10251";
            n.driver_prov = u"Microsoft";
            add_node(std::move(n));
        }

        // 5. PipeWire Audio
        {
            DevNode n;
            n.id = u"ROOT\\MEDIA\\0000";
            n.parent = u"ROOT\\ACPI_HAL\\0000";
            n.desc = u"ChromaOS PipeWire Audio";
            n.mfg = u"Project ChromaOS";
            n.cls_name = u"MEDIA";
            n.cls_guid = kClsMedia;
            n.enumerator = u"ROOT";
            n.service = u"cswaudio";
            n.driver_key = guid_to_u16(kClsMedia) + u"\\0000";
            n.pdo_name = u"\\Device\\00000020";
            n.hw_ids = {u"ROOT\\CHROMA_PIPEWIRE_AUDIO"};
            n.driver_ver = u"1.0.0.0";
            n.driver_prov = u"Project ChromaOS";
            add_node(std::move(n));
        }

        // 6. Network adapter
        {
            DevNode n;
            n.id = u"ROOT\\NET\\0000";
            n.parent = u"ROOT\\ACPI_HAL\\0000";
            n.desc = u"ChromaOS Virtual Network Adapter";
            n.mfg = u"Project ChromaOS";
            n.cls_name = u"Net";
            n.cls_guid = kClsNet;
            n.enumerator = u"ROOT";
            n.service = u"cswnet";
            n.driver_key = guid_to_u16(kClsNet) + u"\\0000";
            n.pdo_name = u"\\Device\\00000021";
            n.hw_ids = {u"ROOT\\CHROMA_NET"};
            n.driver_ver = u"1.0.0.0";
            n.driver_prov = u"Project ChromaOS";
            add_node(std::move(n));
        }

        // 7. Batteries (AC + Dual-Cell)
        {
            DevNode ac;
            ac.id = u"ACPI\\ACPI0003\\0";
            ac.parent = u"ROOT\\ACPI_HAL\\0000";
            ac.desc = u"Microsoft AC Adapter";
            ac.mfg = u"Microsoft";
            ac.cls_name = u"Battery";
            ac.cls_guid = kClsBattery;
            ac.enumerator = u"ACPI";
            ac.service = u"CmBatt";
            ac.driver_key = guid_to_u16(kClsBattery) + u"\\0000";
            ac.pdo_name = u"\\Device\\00000022";
            ac.hw_ids = {u"ACPI\\ACPI0003", u"*ACPI0003"};
            ac.driver_ver = u"10.0.26300.10251";
            ac.driver_prov = u"Microsoft";
            add_node(std::move(ac));

            DevNode bat;
            bat.id = u"ACPI\\PNP0C0A\\0";
            bat.parent = u"ROOT\\ACPI_HAL\\0000";
            bat.desc = u"ChromaOS Dual-Cell Battery";
            bat.mfg = u"Project ChromaOS";
            bat.cls_name = u"Battery";
            bat.cls_guid = kClsBattery;
            bat.enumerator = u"ACPI";
            bat.service = u"CmBatt";
            bat.driver_key = guid_to_u16(kClsBattery) + u"\\0001";
            bat.pdo_name = u"\\Device\\00000023";
            bat.hw_ids = {u"ACPI\\PNP0C0A", u"*PNP0C0A"};
            bat.driver_ver = u"10.0.26300.10251";
            bat.driver_prov = u"Project ChromaOS";
            add_node(std::move(bat));
        }

        // 8. Disk drive
        {
            DevNode n;
            n.id = u"SCSI\\DISK&VEN_CHROMA&PROD_STORAGE\\0";
            n.parent = u"ROOT\\ACPI_HAL\\0000";
            n.desc = u"ChromaOS Storage Volume";
            n.mfg = u"Project ChromaOS";
            n.cls_name = u"DiskDrive";
            n.cls_guid = kClsDisk;
            n.enumerator = u"SCSI";
            n.service = u"disk";
            n.driver_key = guid_to_u16(kClsDisk) + u"\\0000";
            n.pdo_name = u"\\Device\\00000024";
            n.hw_ids = {u"SCSI\\DiskChroma__Storage_________1.0"};
            n.driver_ver = u"10.0.26300.10251";
            n.driver_prov = u"Microsoft";
            add_node(std::move(n));

            s.interfaces.push_back({kIntfDisk,
                                    u"\\\\?\\SCSI#DISK&VEN_CHROMA&PROD_STORAGE#0#" + guid_to_u16(kIntfDisk),
                                    u"SCSI\\DISK&VEN_CHROMA&PROD_STORAGE\\0"});
        }

        // 9. Keyboard & Mouse
        {
            DevNode kb;
            kb.id = u"HID\\CHROMA_KBD\\0";
            kb.parent = u"ROOT\\ACPI_HAL\\0000";
            kb.desc = u"ChromaOS Wayland Keyboard";
            kb.mfg = u"Project ChromaOS";
            kb.cls_name = u"Keyboard";
            kb.cls_guid = kClsKeyboard;
            kb.enumerator = u"HID";
            kb.service = u"kbdhid";
            kb.driver_key = guid_to_u16(kClsKeyboard) + u"\\0000";
            kb.pdo_name = u"\\Device\\00000025";
            kb.hw_ids = {u"HID\\CHROMA_KBD"};
            kb.driver_ver = u"1.0.0.0";
            kb.driver_prov = u"Project ChromaOS";
            add_node(std::move(kb));

            DevNode ms;
            ms.id = u"HID\\CHROMA_MOUSE\\0";
            ms.parent = u"ROOT\\ACPI_HAL\\0000";
            ms.desc = u"ChromaOS Wayland Pointer";
            ms.mfg = u"Project ChromaOS";
            ms.cls_name = u"Mouse";
            ms.cls_guid = kClsMouse;
            ms.enumerator = u"HID";
            ms.service = u"mouhid";
            ms.driver_key = guid_to_u16(kClsMouse) + u"\\0000";
            ms.pdo_name = u"\\Device\\00000026";
            ms.hw_ids = {u"HID\\CHROMA_MOUSE"};
            ms.driver_ver = u"1.0.0.0";
            ms.driver_prov = u"Project ChromaOS";
            add_node(std::move(ms));
        }

        return s;
    }();
    return st;
}

const DevNode* find_node(std::u16string_view id) {
    const auto& s = pnp_state();
    for (const auto& n : s.nodes)
        if (ieq_u16(n.id, id)) return &n;
    return nullptr;
}

const DevClass* find_class(std::u16string_view guid_str) {
    const auto& s = pnp_state();
    for (const auto& c : s.classes)
        if (ieq_u16(c.guid_str, guid_str)) return &c;
    return nullptr;
}

const DeviceInterface* find_interface(std::u16string_view link) {
    const auto& s = pnp_state();
    for (const auto& i : s.interfaces)
        if (ieq_u16(i.link, link)) return &i;
    return nullptr;
}

// Helper: write a CMApi variable-length response {u32 hdr=0x14, NTSTATUS, u32 dataLen, u32 extra, u8 data[]}
NTSTATUS write_var_reply(u64 out_buf, u32 out_len, NTSTATUS status, u32 extra, const void* data, u32 data_len, u64& info) {
    if (out_len < 0x10) return st::BUFFER_TOO_SMALL;
    std::memset(gp<void>(out_buf), 0, std::min<u32>(out_len, 0x14));
    *gp<u32>(out_buf + 0x00) = 0x14;
    *gp<u32>(out_buf + 0x08) = data_len;
    *gp<u32>(out_buf + 0x0C) = extra;
    if (!nt_success(status)) {
        *gp<u32>(out_buf + 0x04) = status;
        info = std::min<u32>(out_len, 0x14);
        return st::SUCCESS;
    }
    if (out_len < 0x10 + data_len) {
        *gp<u32>(out_buf + 0x04) = st::BUFFER_TOO_SMALL;
        info = std::min<u32>(out_len, 0x14);
        return st::SUCCESS;
    }
    *gp<u32>(out_buf + 0x04) = st::SUCCESS;
    if (data && data_len) std::memcpy(gp<u8>(out_buf + 0x10), data, data_len);
    info = 0x10 + data_len;
    return st::SUCCESS;
}

// 0x470823: GetRelatedDeviceInstance (Parent=1, Child=2, Sibling=3)
NTSTATUS handle_related(u64 in_buf, u32 in_len, u64 out_buf, u32 out_len, u64& info) {
    if (in_len < 0x24 || out_len < 0x14) return st::INVALID_PARAMETER;
    u64 id_ptr = *gp<u64>(in_buf + 0x10);
    u32 id_len = *gp<u32>(in_buf + 0x18);
    u32 rel = *gp<u32>(in_buf + 0x1C);
    std::u16string id = read_guest_u16(id_ptr, id_len);
    const DevNode* n = find_node(id);
    if (!n) return write_var_reply(out_buf, out_len, st::OBJECT_NAME_NOT_FOUND, 0, nullptr, 0, info);

    std::u16string target;
    if (rel == 1) {  // Parent
        target = n->parent;
    } else if (rel == 2) {  // Child
        if (!n->children.empty()) target = n->children.front();
    } else if (rel == 3) {  // Sibling
        if (const DevNode* p = find_node(n->parent)) {
            for (size_t i = 0; i + 1 < p->children.size(); ++i) {
                if (ieq_u16(p->children[i], n->id)) {
                    target = p->children[i + 1];
                    break;
                }
            }
        }
    }
    if (target.empty()) return write_var_reply(out_buf, out_len, st::OBJECT_NAME_NOT_FOUND, 0, nullptr, 0, info);
    auto bytes = encode_u16(target);
    return write_var_reply(out_buf, out_len, st::SUCCESS, 0, bytes.data(), static_cast<u32>(bytes.size()), info);
}

// 0x470843: ValidateDeviceInstance (CM_Locate_DevNodeW)
NTSTATUS handle_validate(u64 in_buf, u32 in_len, u64 out_buf, u32 out_len, u64& info) {
    if (in_len < 0x1C || out_len < 0x08) return st::INVALID_PARAMETER;
    u64 id_ptr = *gp<u64>(in_buf + 0x10);
    u32 id_len = *gp<u32>(in_buf + 0x18);
    std::u16string id = read_guest_u16(id_ptr, id_len);
    *gp<u32>(out_buf + 0x00) = 0x08;
    *gp<u32>(out_buf + 0x04) = find_node(id) ? st::SUCCESS : st::OBJECT_NAME_NOT_FOUND;
    info = 0x08;
    return st::SUCCESS;
}

// 0x470827: GetDeviceStatus (CM_Get_DevNode_Status)
NTSTATUS handle_status(u64 in_buf, u32 in_len, u64 out_buf, u32 out_len, u64& info) {
    if (in_len < 0x1C || out_len < 0x14) return st::INVALID_PARAMETER;
    u64 id_ptr = *gp<u64>(in_buf + 0x10);
    u32 id_len = *gp<u32>(in_buf + 0x18);
    const DevNode* n = find_node(read_guest_u16(id_ptr, id_len));
    std::memset(gp<void>(out_buf), 0, 0x14);
    *gp<u32>(out_buf + 0x00) = 0x14;
    if (!n) {
        *gp<u32>(out_buf + 0x04) = st::OBJECT_NAME_NOT_FOUND;
    } else {
        *gp<u32>(out_buf + 0x04) = st::SUCCESS;
        *gp<u32>(out_buf + 0x08) = n->status;
        *gp<u32>(out_buf + 0x0C) = 0;  // ProblemNumber = 0
        *gp<u32>(out_buf + 0x10) = 0;  // ProblemStatus = 0
    }
    info = 0x14;
    return st::SUCCESS;
}

// 0x470803: GetDeviceIdList (CM_Get_Device_ID_List / Size)
NTSTATUS handle_id_list(u64 in_buf, u32 in_len, u64 out_buf, u32 out_len, u64& info) {
    if (in_len < 0x18 || out_len < 0x14) return st::INVALID_PARAMETER;
    u32 flags = *gp<u32>(in_buf + 0x04);
    u64 filt_ptr = *gp<u64>(in_buf + 0x08);
    u32 filt_len = *gp<u32>(in_buf + 0x10);
    std::u16string filt = read_guest_u16(filt_ptr, filt_len);
    const u32 mode = flags & 0xFFFF;  // low bits hold filter kind (0=none, 1=enumerator, 2=service, 0x200=class...)

    std::vector<std::u16string> ids;
    for (const auto& n : pnp_state().nodes) {
        if (!filt.empty()) {
            bool ok = ieq_u16(n.enumerator, filt) || ieq_u16(n.service, filt) ||
                      ieq_u16(n.cls_guid_str, filt) || ieq_u16(n.id, filt) || ieq_u16(n.cls_name, filt);
            if (!ok) continue;
        }
        (void)mode;
        ids.push_back(n.id);
    }
    auto bytes = encode_multi_u16(ids);
    return write_var_reply(out_buf, out_len, st::SUCCESS, 0, bytes.data(), static_cast<u32>(bytes.size()), info);
}

// 0x470807: GetDeviceInterfaceList (CM_Get_Device_Interface_ListW / SetupDiGetClassDevsW)
NTSTATUS handle_interface_list(u64 in_buf, u32 in_len, u64 out_buf, u32 out_len, u64& info) {
    if (in_len < 0x24 || out_len < 0x14) return st::INVALID_PARAMETER;
    Guid cls{};
    std::memcpy(&cls, gp<const void>(in_buf + 0x08), 16);
    u64 dev_ptr = *gp<u64>(in_buf + 0x18);
    u32 dev_len = *gp<u32>(in_buf + 0x20);
    std::u16string dev = read_guest_u16(dev_ptr, dev_len);

    std::vector<std::u16string> links;
    for (const auto& itf : pnp_state().interfaces) {
        if (!(itf.cls == cls)) continue;
        if (!dev.empty() && !ieq_u16(itf.dev_id, dev)) continue;
        links.push_back(itf.link);
    }
    auto bytes = encode_multi_u16(links);
    return write_var_reply(out_buf, out_len, st::SUCCESS, 0, bytes.data(), static_cast<u32>(bytes.size()), info);
}

// 0x47080B: EnumerateClasses (CM_Enumerate_Classes)
NTSTATUS handle_enum_classes(u64 in_buf, u32 in_len, u64 out_buf, u32 out_len, u64& info) {
    if (in_len < 0x10 || out_len < 0x14) return st::INVALID_PARAMETER;
    u32 obj_type = *gp<u32>(in_buf + 0x08);  // 2 = setup class, 3 = interface class
    u32 idx = *gp<u32>(in_buf + 0x0C);
    if (obj_type == 3) {
        static const Guid kIntfs[] = {kIntfDisplayAdapter, kIntfDisplayArrival, kIntfMonitor, kIntfDisk};
        if (idx >= std::size(kIntfs))
            return write_var_reply(out_buf, out_len, 0x8000001Au /*STATUS_NO_MORE_ENTRIES*/, 0, nullptr, 0, info);
        auto bytes = encode_u16(guid_to_u16(kIntfs[idx]));
        return write_var_reply(out_buf, out_len, st::SUCCESS, 0, bytes.data(), static_cast<u32>(bytes.size()), info);
    }
    const auto& classes = pnp_state().classes;
    if (idx >= classes.size())
        return write_var_reply(out_buf, out_len, 0x8000001Au /*STATUS_NO_MORE_ENTRIES*/, 0, nullptr, 0, info);
    auto bytes = encode_u16(classes[idx].guid_str);
    return write_var_reply(out_buf, out_len, st::SUCCESS, 0, bytes.data(), static_cast<u32>(bytes.size()), info);
}

bool get_device_prop(const DevNode& n, const DevPropKey& k, u32& type, std::vector<u8>& val) {
    if (k.fmtid == kFmtName && k.pid == 10) {
        type = kPropString; val = encode_u16(n.friendly_name); return true;
    }
    if (k.fmtid == kFmtDevice) {
        switch (k.pid) {
        case 2:  type = kPropString;     val = encode_u16(n.desc); return true;                 // DeviceDesc
        case 3:  type = kPropStringList; val = encode_multi_u16(n.hw_ids); return true;         // HardwareIds
        case 4:  type = kPropStringList; val = encode_multi_u16(n.compat_ids); return true;     // CompatibleIds
        case 6:  type = kPropString;     val = encode_u16(n.service); return !n.service.empty();// Service
        case 9:  type = kPropString;     val = encode_u16(n.cls_name); return true;             // Class
        case 10: type = kPropGuid;       val = encode_guid(n.cls_guid); return true;            // ClassGuid
        case 11: type = kPropString;     val = encode_u16(n.driver_key); return !n.driver_key.empty(); // Driver
        case 12: type = kPropUint32;     val = encode_u32(0); return true;                      // ConfigFlags
        case 13: type = kPropString;     val = encode_u16(n.mfg); return true;                  // Manufacturer
        case 14: type = kPropString;     val = encode_u16(n.friendly_name); return true;        // FriendlyName
        case 15: type = kPropString;     val = encode_u16(n.location); return !n.location.empty(); // LocationInfo
        case 16: type = kPropString;     val = encode_u16(n.pdo_name); return !n.pdo_name.empty(); // PDOName
        case 17: type = kPropUint32;     val = encode_u32(0); return true;                      // Capabilities
        case 24: type = kPropString;     val = encode_u16(n.enumerator); return true;           // EnumeratorName
        case 25: type = kPropUint32;     val = encode_u32(0); return true;                      // DevType
        case 30: type = kPropUint32;     val = encode_u32(0); return true;                      // Address
        }
    }
    if (k.fmtid == kFmtInstance) {
        if (k.pid == 256) { type = kPropString; val = encode_u16(n.id); return true; }          // InstanceId
    }
    if (k.fmtid == kFmtDevRel) {
        switch (k.pid) {
        case 2: type = kPropUint32; val = encode_u32(n.status); return true;                    // DevNodeStatus
        case 3: type = kPropUint32; val = encode_u32(0); return true;                           // ProblemCode
        case 8: if (n.parent.empty()) return false;
                type = kPropString; val = encode_u16(n.parent); return true;                    // Parent
        case 9: if (n.children.empty()) return false;
                type = kPropStringList; val = encode_multi_u16(n.children); return true;        // Children
        }
    }
    if (k.fmtid == kFmtPresent) {
        if (k.pid == 5) { type = kPropBoolean; val = encode_bool(true); return true; }          // IsPresent
        if (k.pid == 6) { type = kPropBoolean; val = encode_bool(false); return true; }         // HasProblem
        if (k.pid == 4) { type = kPropString;  val = encode_u16(n.location); return !n.location.empty(); }
    }
    if (k.fmtid == kFmtDriver) {
        if (k.pid == 2) { type = kPropFileTime; val = encode_u64(134091072000000000ULL); return true; }  // DriverDate (2026-12-01)
        if (k.pid == 3) { type = kPropString; val = encode_u16(n.driver_ver); return !n.driver_ver.empty(); }
        if (k.pid == 4) { type = kPropString; val = encode_u16(n.desc); return true; }
        if (k.pid == 9) { type = kPropString; val = encode_u16(n.driver_prov); return !n.driver_prov.empty(); }
    }
    if (k.fmtid == kFmtGpu && n.cls_guid == kClsDisplay) {
        if (k.pid == 2) { type = kPropUint64; val = encode_u64(0x00009A5FULL); return true; }  // DEVPKEY_Gpu_Luid
        if (k.pid == 3) { type = kPropUint32; val = encode_u32(0); return true; }              // DEVPKEY_Gpu_PhysicalAdapterIndex
    }
    return false;
}

bool get_class_prop(const DevClass& c, const DevPropKey& k, u32& type, std::vector<u8>& val) {
    if (k.fmtid == kFmtName && k.pid == 10) {
        type = kPropString; val = encode_u16(c.display_name); return true;
    }
    if (k.fmtid == kFmtClass) {
        if (k.pid == 2) { type = kPropString; val = encode_u16(c.display_name); return true; }   // Class_Name
        if (k.pid == 3) { type = kPropString; val = encode_u16(c.class_name); return true; }     // Class_ClassName
        if (k.pid == 5) { type = kPropString; val = encode_u16(c.icon_path); return true; }      // Class_Icon
        if (k.pid == 12){ type = kPropStringList; val = encode_multi_u16({c.icon_path}); return true; } // IconPath
    }
    if (k.fmtid == kFmtClassProp) {
        if (k.pid == 19) { type = kPropBoolean; val = encode_bool(false); return true; }         // NoDisplayClass = FALSE
        if (k.pid == 20) { type = kPropBoolean; val = encode_bool(false); return true; }         // SilentInstall
    }
    return false;
}

bool get_interface_prop(const DeviceInterface& itf, const DevPropKey& k, u32& type, std::vector<u8>& val) {
    if (k.fmtid == kFmtInstance && k.pid == 256) {
        type = kPropString; val = encode_u16(itf.dev_id); return true;
    }
    if (k.fmtid == kFmtName && k.pid == 10) {
        type = kPropString; val = encode_u16(itf.link); return true;
    }
    if (k.fmtid == kFmtInterface) {
        if (k.pid == 2) { type = kPropString;  val = encode_u16(itf.dev_id); return true; }      // FriendlyName
        if (k.pid == 3) { type = kPropBoolean; val = encode_bool(true); return true; }           // Enabled
        if (k.pid == 4) { type = kPropGuid;    val = encode_guid(itf.cls); return true; }        // ClassGuid
        if (k.pid == 5) { type = kPropString;  val = encode_u16(u""); return true; }             // ReferenceString
        if (k.pid == 6) { type = kPropBoolean; val = encode_bool(false); return true; }          // Restricted
    }
    if (const DevNode* n = find_node(itf.dev_id)) {
        if (get_device_prop(*n, k, type, val)) return true;
    }
    return false;
}

// 0x470813: GetObjectProperty
NTSTATUS handle_get_prop(u64 in_buf, u32 in_len, u64 out_buf, u32 out_len, u64& info) {
    if (in_len < 0x30 || out_len < 0x14) return st::INVALID_PARAMETER;
    u32 obj_type = *gp<u32>(in_buf + 0x08);
    u64 id_ptr = *gp<u64>(in_buf + 0x10);
    u32 id_len = *gp<u32>(in_buf + 0x18);
    DevPropKey key{};
    std::memcpy(&key.fmtid, gp<const void>(in_buf + 0x1C), 16);
    key.pid = *gp<u32>(in_buf + 0x2C);
    std::u16string id = read_guest_u16(id_ptr, id_len);

    u32 ptype = 0;
    std::vector<u8> val;
    bool found = false;
    if (obj_type == 1) {
        if (const DevNode* n = find_node(id)) {
            found = get_device_prop(*n, key, ptype, val);
        }
    } else if (obj_type == 2) {
        if (const DevClass* c = find_class(id)) found = get_class_prop(*c, key, ptype, val);
    } else if (obj_type == 3 || obj_type == 4 || id.starts_with(u"\\\\?\\")) {
        if (const DeviceInterface* itf = find_interface(id)) {
            found = get_interface_prop(*itf, key, ptype, val);
        } else if (!id.empty() && id[0] == u'{') {
            // Device Interface Class object (obj_type == 3, id == "{interface-class-guid}")
            for (const auto& itf : pnp_state().interfaces) {
                if (ieq_u16(guid_to_u16(itf.cls), id)) {
                    if (key.fmtid == kFmtIntfClass && key.pid == 2) {  // DEVPKEY_DeviceInterfaceClass_DefaultInterface
                        ptype = kPropString; val = encode_u16(itf.link); found = true;
                    } else if (key.fmtid == kFmtName && key.pid == 10) {
                        ptype = kPropString; val = encode_u16(id); found = true;
                    }
                    break;
                }
            }
        }
        if (!found) {
            PN_INFO("[cmapi] missed intf prop obj=%u id='%s' key=%s:%u",
                    obj_type, narrow(id).c_str(), narrow(guid_to_u16(key.fmtid)).c_str(), key.pid);
        }
    }
    if (!found) return write_var_reply(out_buf, out_len, st::OBJECT_NAME_NOT_FOUND, 0, nullptr, 0, info);
    return write_var_reply(out_buf, out_len, st::SUCCESS, ptype, val.data(), static_cast<u32>(val.size()), info);
}

// 0x47081B: GetRegistryProperty (CM_Get_DevNode_Registry_PropertyW / CM_Get_Class_Registry_PropertyW)
NTSTATUS handle_get_reg_prop(u64 in_buf, u32 in_len, u64 out_buf, u32 out_len, u64& info) {
    if (in_len < 0x20 || out_len < 0x14) return st::INVALID_PARAMETER;
    u32 obj_type = *gp<u32>(in_buf + 0x08);
    std::u16string id = read_guest_u16(*gp<u64>(in_buf + 0x10), *gp<u32>(in_buf + 0x18));
    u32 prop_id = *gp<u32>(in_buf + 0x1C);

    u32 rtype = 0;
    std::vector<u8> val;
    bool found = false;
    if (obj_type == 1) {
        if (const DevNode* n = find_node(id)) {
            switch (prop_id) {
            case 1:  rtype = reg::REG_SZ;       val = encode_u16(n->desc); found = true; break;            // CM_DRP_DEVICEDESC
            case 2:  rtype = reg::REG_MULTI_SZ; val = encode_multi_u16(n->hw_ids); found = !n->hw_ids.empty(); break; // CM_DRP_HARDWAREID
            case 3:  rtype = reg::REG_MULTI_SZ; val = encode_multi_u16(n->compat_ids); found = !n->compat_ids.empty(); break; // CM_DRP_COMPATIBLEIDS
            case 5:  rtype = reg::REG_SZ;       val = encode_u16(n->service); found = !n->service.empty(); break; // CM_DRP_SERVICE
            case 8:  rtype = reg::REG_SZ;       val = encode_u16(n->cls_name); found = true; break;        // CM_DRP_CLASS
            case 9:  rtype = reg::REG_SZ;       val = encode_u16(n->cls_guid_str); found = true; break;    // CM_DRP_CLASSGUID
            case 10: rtype = reg::REG_SZ;       val = encode_u16(n->driver_key); found = !n->driver_key.empty(); break; // CM_DRP_DRIVER
            case 11: rtype = reg::REG_DWORD;    val = encode_u32(0); found = true; break;                  // CM_DRP_CONFIGFLAGS
            case 12: rtype = reg::REG_SZ;       val = encode_u16(n->mfg); found = true; break;             // CM_DRP_MFG
            case 13: rtype = reg::REG_SZ;       val = encode_u16(n->friendly_name); found = true; break;   // CM_DRP_FRIENDLYNAME
            case 14: rtype = reg::REG_SZ;       val = encode_u16(n->location); found = !n->location.empty(); break; // CM_DRP_LOCATION_INFORMATION
            case 15: rtype = reg::REG_SZ;       val = encode_u16(n->pdo_name); found = !n->pdo_name.empty(); break; // CM_DRP_PHYSICAL_DEVICE_OBJECT_NAME
            case 16: rtype = reg::REG_DWORD;    val = encode_u32(0); found = true; break;                  // CM_DRP_CAPABILITIES
            case 23: rtype = reg::REG_SZ;       val = encode_u16(n->enumerator); found = true; break;      // CM_DRP_ENUMERATOR_NAME
            case 26: rtype = reg::REG_DWORD;    val = encode_u32(0); found = true; break;                  // CM_DRP_DEVTYPE
            case 29: rtype = reg::REG_DWORD;    val = encode_u32(0); found = true; break;                  // CM_DRP_ADDRESS
            }
        }
    } else if (obj_type == 2) {
        if (const DevClass* c = find_class(id)) {
            if (prop_id == 1 || prop_id == 8) {
                rtype = reg::REG_SZ; val = encode_u16(c->display_name); found = true;
            } else if (prop_id == 26 || prop_id == 28) {
                rtype = reg::REG_DWORD; val = encode_u32(0); found = true;
            }
        }
    }
    if (!found) return write_var_reply(out_buf, out_len, st::OBJECT_NAME_NOT_FOUND, 0, nullptr, 0, info);
    return write_var_reply(out_buf, out_len, st::SUCCESS, rtype, val.data(), static_cast<u32>(val.size()), info);
}

// 0x47085B: OpenObjectKey (CM_Open_DevNode_Key / CM_Open_Class_Key)
NTSTATUS handle_open_key(u64 in_buf, u32 in_len, u64 out_buf, u32 out_len, u64& info) {
    if (in_len < 0x28 || out_len < 0x10) return st::INVALID_PARAMETER;
    u32 flags = *gp<u32>(in_buf + 0x04);
    u32 obj_type = *gp<u32>(in_buf + 0x08);
    std::u16string id = read_guest_u16(*gp<u64>(in_buf + 0x10), *gp<u32>(in_buf + 0x18));
    u32 sam = *gp<u32>(in_buf + 0x1C);
    u32 disp = *gp<u32>(in_buf + 0x20);  // 1 = open existing, 2 = create

    std::u16string path;
    if (obj_type == 1) {
        const DevNode* n = find_node(id);
        if (!n) {
            std::memset(gp<void>(out_buf), 0, 0x10);
            *gp<u32>(out_buf + 0x00) = 0x10;
            *gp<u32>(out_buf + 0x04) = st::OBJECT_NAME_NOT_FOUND;
            info = 0x10;
            return st::SUCCESS;
        }
        // flags bit 0x2 = CM_REGISTRY_SOFTWARE (driver key under Control\Class\<guid>\0000)
        if ((flags & 0x2) && !n->driver_key.empty())
            path = u"\\REGISTRY\\MACHINE\\SYSTEM\\CurrentControlSet\\Control\\Class\\" + n->driver_key;
        else
            path = u"\\REGISTRY\\MACHINE\\SYSTEM\\CurrentControlSet\\Enum\\" + n->id;
    } else if (obj_type == 2) {
        path = u"\\REGISTRY\\MACHINE\\SYSTEM\\CurrentControlSet\\Control\\Class\\" + id;
    } else {
        std::memset(gp<void>(out_buf), 0, 0x10);
        *gp<u32>(out_buf + 0x00) = 0x10;
        *gp<u32>(out_buf + 0x04) = st::OBJECT_NAME_NOT_FOUND;
        info = 0x10;
        return st::SUCCESS;
    }

    // Ensure the registry path exists (or open if already present)
    {
        RegistryLock lk;
        std::shared_ptr<RegNode> node;
        if (!nt_success(reg_open(path, false, node)) && (disp == 2 || obj_type == 1 || obj_type == 2)) {
            bool created = false;
            // Create parent components iteratively
            size_t pos = std::u16string(u"\\REGISTRY\\MACHINE\\SYSTEM").size();
            while (pos < path.size()) {
                size_t next = path.find(u'\\', pos + 1);
                if (next == std::u16string::npos) next = path.size();
                reg_create(path.substr(0, next), reg::OPTION_VOLATILE, u"", node, created);
                pos = next;
            }
        }
    }

    auto key_obj = open_key_path(path);
    std::memset(gp<void>(out_buf), 0, 0x10);
    *gp<u32>(out_buf + 0x00) = 0x10;
    if (!key_obj) {
        *gp<u32>(out_buf + 0x04) = st::OBJECT_NAME_NOT_FOUND;
    } else {
        u64 h = handles().insert(std::move(key_obj), sam ? sam : 0x20019, 0);
        *gp<u32>(out_buf + 0x04) = st::SUCCESS;
        *gp<u32>(out_buf + 0x08) = static_cast<u32>(h);
    }
    info = 0x10;
    return st::SUCCESS;
}

}  // namespace

NTSTATUS cmapi_ioctl(u32 code, u64 in_buf, u32 in_len, u64 out_buf, u32 out_len, u64& info) {
    info = 0;
    switch (code) {
    case 0x470803: return handle_id_list(in_buf, in_len, out_buf, out_len, info);
    case 0x470807: return handle_interface_list(in_buf, in_len, out_buf, out_len, info);
    case 0x47080B: return handle_enum_classes(in_buf, in_len, out_buf, out_len, info);
    case 0x470813: return handle_get_prop(in_buf, in_len, out_buf, out_len, info);
    case 0x47081B: return handle_get_reg_prop(in_buf, in_len, out_buf, out_len, info);
    case 0x470823: return handle_related(in_buf, in_len, out_buf, out_len, info);
    case 0x470827: return handle_status(in_buf, in_len, out_buf, out_len, info);
    case 0x470843: return handle_validate(in_buf, in_len, out_buf, out_len, info);
    case 0x47085B: return handle_open_key(in_buf, in_len, out_buf, out_len, info);
    default:
        PN_INFO("[cmapi] unhandled ioctl 0x%x (in=%u out=%u)", code, in_len, out_len);
        if (out_buf && out_len >= 8) {
            std::memset(gp<void>(out_buf), 0, std::min<u32>(out_len, 0x14));
            *gp<u32>(out_buf + 0x00) = std::min<u32>(out_len, 0x14);
            *gp<u32>(out_buf + 0x04) = st::NOT_SUPPORTED;
            info = std::min<u32>(out_len, 0x14);
            return st::SUCCESS;
        }
        return st::NOT_SUPPORTED;
    }
}

}  // namespace pn
