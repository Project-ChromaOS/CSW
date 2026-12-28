// \Device\PcwDrv: how programs that show performance counters reach the providers of the newer kind.
// Programs may register counter sets and query them. "Processor Information" is the kernel's own and has
// real values; queries for other sets find no instances, as on a machine without the hardware or driver
// that a counter set is about.
#include "pcw.hpp"

#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <vector>

#include "../boot.hpp"
#include "../hostinfo.hpp"
#include "../ke.hpp"
#include "../log.hpp"
#include "../syscall.hpp"
#include "afd.hpp"

namespace pn {

namespace {

struct Item {
    u32 id;
    std::u16string set, instance;  // the instance may have wildcards
    u64 user, mask;                // mask: the counters wanted
};
struct Query {
    std::mutex mu;
    std::vector<Item> items;
};

// The counters of one instance of "Processor Information", by number.
struct Processor {
    std::u16string name;
    u64 v[64] = {};
};

// Counters of 8 bytes; the rest have 4. (Their types are in the registry, under Perflib\_V2Providers.)
constexpr u64 kLarge = 1ull << 0 | 1ull << 1 | 1ull << 2 | 1ull << 4 | 1ull << 5 | 7ull << 8 | 7ull << 12 | 1ull << 15 |
                       1ull << 21 | 1ull << 22 | 1ull << 23 | 1ull << 24 | 1ull << 26 | 1ull << 28 | 1ull << 32 | 1ull << 33;

// Performance is work done against that at the nominal speed, so it has to be summed up over time.
struct Sum {
    u64 at = 0, busy = 0;
    u64 performance = 0, utility = 0, frequency = 0;  // percent, or MHz, times 100 ns
};

std::vector<Processor> processors() {
    static std::mutex mu;
    static std::vector<Sum> sums;
    std::lock_guard lk(mu);
    auto cpus = cpu_times();
    sums.resize(cpus.size());
    u64 now = interrupt_time_100ns();
    std::vector<Processor> out;
    Processor total;
    for (size_t i = 0; i < cpus.size(); ++i) {
        const CpuTimes& t = cpus[i];
        Sum& s = sums[i];
        u64 busy = t.user + t.kernel, percent = t.mhz * 100ull / t.max_mhz;
        s.performance += (now - s.at) * percent;
        s.frequency += (now - s.at) * t.mhz;
        if (busy > s.busy) s.utility += (busy - s.busy) * percent;
        s.at = now;
        s.busy = std::max(s.busy, busy);
        Processor p;
        p.name = u"0,";
        for (char c : std::to_string(i)) p.name += static_cast<char16_t>(c);
        p.v[0] = p.v[8] = p.v[9] = t.idle;
        p.v[1] = t.user;
        p.v[2] = t.kernel;
        p.v[15] = t.idle;
        p.v[17] = t.mhz;
        p.v[18] = percent;
        p.v[22] = p.v[25] = p.v[27] = p.v[29] = p.v[34] = now;
        p.v[24] = s.performance;
        p.v[26] = s.utility;
        p.v[33] = s.frequency;
        p.v[28] = busy ? static_cast<u64>(static_cast<double>(s.utility) * static_cast<double>(t.kernel) / static_cast<double>(busy)) : 0;
        p.v[30] = 100;
        for (int k = 0; k < 64; ++k) total.v[k] += p.v[k];
        out.push_back(std::move(p));
    }
    for (u64& v : total.v) v /= std::max<size_t>(1, cpus.size());
    total.name = u"0,_Total";
    out.push_back(total);
    total.name = u"_Total";
    out.push_back(std::move(total));
    return out;
}

bool same(std::u16string_view a, std::u16string_view b) {
    auto up = [](char16_t c) { return c >= u'a' && c <= u'z' ? static_cast<char16_t>(c - 32) : c; };
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (up(a[i]) != up(b[i])) return false;
    return true;
}

bool matches(std::u16string_view name, std::u16string_view mask) {
    if (mask.empty()) return name.empty();
    if (mask[0] == u'*') return matches(name, mask.substr(1)) || (!name.empty() && matches(name.substr(1), mask));
    if (name.empty()) return false;
    return (mask[0] == u'?' || same(mask.substr(0, 1), name.substr(0, 1))) && matches(name.substr(1), mask.substr(1));
}

struct GpuTelemetry {
    u64 util_pct = 2;       // 0..100
    u64 ded_used = 0;       // bytes
    u64 shared_used = 0;    // bytes
    u64 committed = 0;      // bytes
    u64 run_3d = 0;         // cumulative 100ns ticks
    u64 run_copy = 0;       // cumulative 100ns ticks
};

u64 read_sysfs_u64(const char* path) {
    FILE* f = std::fopen(path, "r");
    if (!f) return 0;
    unsigned long long v = 0;
    if (std::fscanf(f, "%llu", &v) != 1) v = 0;
    std::fclose(f);
    return static_cast<u64>(v);
}

GpuTelemetry sample_gpu() {
    static std::mutex mu;
    static u64 last_ts = 0, run_3d = 0, run_copy = 0;
    std::lock_guard lk(mu);

    const u64 now = interrupt_time_100ns();
    u64 cur = read_sysfs_u64("/sys/class/devfreq/3d00000.gpu/cur_freq");
    u64 mn  = read_sysfs_u64("/sys/class/devfreq/3d00000.gpu/min_freq");
    u64 mx  = read_sysfs_u64("/sys/class/devfreq/3d00000.gpu/max_freq");
    u64 pct = 2;
    if (mx > 0 && cur > 0) {
        if (cur <= mn) {
            pct = 2;
        } else {
            pct = std::clamp<u64>((cur - mn) * 95 / std::max<u64>(1, mx - mn) + 5, 3, 100);
        }
    }
    if (last_ts != 0 && now > last_ts) {
        const u64 dt = now - last_ts;
        run_3d += dt * pct / 100;
        run_copy += dt * std::min<u64>(pct / 4, 15) / 100;
    }
    last_ts = now;

    // Report realistic baseline framebuffer + compositor usage against dedicated & shared pools
    const u64 phys = u64(sysconf(_SC_PHYS_PAGES)) * 4096;
    const u64 ded_used = std::min<u64>(phys / 64, 192ull << 20);
    const u64 shared_used = std::min<u64>(phys / 128, 64ull << 20);
    return GpuTelemetry{pct, ded_used, shared_used, ded_used + shared_used, run_3d, run_copy};
}

// The answer to a query: {size, offset of the first block}, then a block for every item
// {size, offset of its first instance, number of instances, status, item, -, user data:64},
// the instances {size, id, offset of the counters, their number, name}
// and the counters {size, id:16, bytes:16, value}. Offsets are from the start of what has them.
std::string collect(Query& q) {
    std::string out;
    auto put = [&](size_t at, u32 v) { std::memcpy(out.data() + at, &v, 4); };
    auto align = [&] { out.resize((out.size() + 7) & ~size_t{7}); };
    auto emit_u64_instance = [&](u32 inst_id, std::u16string_view name, u64 mask,
                                 const std::initializer_list<std::pair<u32, u64>>& vals,
                                 std::u16string_view filter, u32& count) {
        if (!matches(name, filter.empty() ? u"*" : filter)) return;
        size_t at = out.size();
        out.resize(at + 0x10);
        out.append(reinterpret_cast<const char*>(name.data()), name.size() * 2);
        out.append("\0\0", 2);
        align();
        put(at + 4, inst_id);
        put(at + 8, static_cast<u32>(out.size() - at));
        u32 counters = 0;
        for (const auto& [cid, val] : vals) {
            if (!(mask >> cid & 1)) continue;
            size_t c = out.size();
            out.resize(c + 0x10);
            put(c, 0x10);
            put(c + 4, cid | (8u << 16));
            std::memcpy(out.data() + c + 8, &val, 8);
            ++counters;
        }
        put(at + 0xC, counters);
        put(at, static_cast<u32>(out.size() - at));
        ++count;
    };

    const bool gpu_enabled = [] {
        const char* v = std::getenv("POCKETNT_GPU");
        return !(v && *v == '0');
    }();
    GpuTelemetry gpu{};
    bool gpu_sampled = false;
    auto get_gpu = [&]() -> const GpuTelemetry& {
        if (!gpu_sampled) { gpu = sample_gpu(); gpu_sampled = true; }
        return gpu;
    };

    out.resize(8);
    std::lock_guard lk(q.mu);
    for (const Item& item : q.items) {
        size_t block = out.size();
        out.resize(block + 0x20);
        u32 count = 0;
        if (same(item.set, u"Processor Information")) {
            u32 id = 0;
            for (const Processor& p : processors()) {
                ++id;
                if (!matches(p.name, item.instance.empty() ? u"*" : std::u16string_view(item.instance))) continue;
                size_t at = out.size();
                out.resize(at + 0x10);
                out.append(reinterpret_cast<const char*>(p.name.c_str()), (p.name.size() + 1) * 2);
                align();
                // The group's number in the upper half. Task Manager finds the sum of all by its number, not by its name.
                put(at + 4, p.name == u"_Total" ? 0xFFFFFFFF : p.name == u"0,_Total" ? 0xFFFF : id - 1);
                put(at + 8, static_cast<u32>(out.size() - at));
                u32 counters = 0;
                for (u32 k = 0; k <= 34; ++k) {
                    if (!(item.mask >> k & 1)) continue;
                    u16 bytes = kLarge >> k & 1 ? 8 : 4;
                    size_t c = out.size();
                    out.resize(c + 0x10);
                    put(c, 0x10);
                    put(c + 4, k | static_cast<u32>(bytes) << 16);
                    std::memcpy(out.data() + c + 8, &p.v[k], bytes);
                    ++counters;
                }
                put(at + 0xC, counters);
                put(at, static_cast<u32>(out.size() - at));
                ++count;
            }
        } else if (gpu_enabled && same(item.set, u"GPU Engine")) {
            const auto& g = get_gpu();
            emit_u64_instance(0, u"pid_4_luid_0x00000000_0x00009A5F_phys_0_eng_0_engtype_3D",
                              item.mask, {{1, g.run_3d}, {2, g.run_3d}}, item.instance, count);
            emit_u64_instance(1, u"pid_4_luid_0x00000000_0x00009A5F_phys_0_eng_1_engtype_Copy",
                              item.mask, {{1, g.run_copy}, {2, g.run_copy}}, item.instance, count);
            emit_u64_instance(2, u"pid_4_luid_0x00000000_0x00009A5F_phys_0_eng_2_engtype_VideoDecode",
                              item.mask, {{1, 0}, {2, 0}}, item.instance, count);
            emit_u64_instance(3, u"pid_4_luid_0x00000000_0x00009A5F_phys_0_eng_3_engtype_VideoEncode",
                              item.mask, {{1, 0}, {2, 0}}, item.instance, count);
        } else if (gpu_enabled && same(item.set, u"GPU Adapter Memory")) {
            const auto& g = get_gpu();
            emit_u64_instance(0, u"luid_0x00000000_0x00009A5F_phys_0",
                              item.mask, {{1, g.committed}, {2, g.ded_used}, {3, g.shared_used}}, item.instance, count);
        } else if (gpu_enabled && same(item.set, u"GPU Local Adapter Memory")) {
            const auto& g = get_gpu();
            emit_u64_instance(0, u"luid_0x00000000_0x00009A5F_phys_0_part_0",
                              item.mask, {{1, g.ded_used}}, item.instance, count);
        } else if (gpu_enabled && same(item.set, u"GPU Non Local Adapter Memory")) {
            const auto& g = get_gpu();
            emit_u64_instance(0, u"luid_0x00000000_0x00009A5F_phys_0_part_0",
                              item.mask, {{1, g.shared_used}}, item.instance, count);
        } else if (gpu_enabled && same(item.set, u"GPU Process Memory")) {
            const auto& g = get_gpu();
            emit_u64_instance(0, u"pid_4_luid_0x00000000_0x00009A5F_phys_0",
                              item.mask, {{1, g.committed}, {2, g.ded_used}, {3, g.shared_used}, {4, g.ded_used}, {5, g.shared_used}},
                              item.instance, count);
        }
        put(block, static_cast<u32>(out.size() - block));
        put(block + 4, 0x20);
        put(block + 8, count);
        std::memcpy(out.data() + block + 0x10, &item.mask, 8);
        std::memcpy(out.data() + block + 0x18, &item.user, 8);
    }
    put(0, static_cast<u32>(out.size()));
    put(4, 8);
    return out;
}

std::string enumerate_instances(std::u16string_view set, std::u16string_view mask) {
    const std::u16string_view filt = mask.empty() ? u"*" : mask;
    std::vector<std::pair<u32, std::u16string>> insts;
    const bool gpu_enabled = [] {
        const char* v = std::getenv("POCKETNT_GPU");
        return !(v && *v == '0');
    }();
    if (same(set, u"Processor Information")) {
        u32 id = 0;
        for (const Processor& p : processors()) {
            if (matches(p.name, filt)) insts.emplace_back(id, p.name);
            ++id;
        }
    } else if (gpu_enabled && same(set, u"GPU Engine")) {
        const char16_t* names[] = {
            u"pid_4_luid_0x00000000_0x00009A5F_phys_0_eng_0_engtype_3D",
            u"pid_4_luid_0x00000000_0x00009A5F_phys_0_eng_1_engtype_Copy",
            u"pid_4_luid_0x00000000_0x00009A5F_phys_0_eng_2_engtype_VideoDecode",
            u"pid_4_luid_0x00000000_0x00009A5F_phys_0_eng_3_engtype_VideoEncode",
        };
        for (u32 i = 0; i < 4; ++i)
            if (matches(names[i], filt)) insts.emplace_back(i, names[i]);
    } else if (gpu_enabled && same(set, u"GPU Adapter Memory")) {
        if (matches(u"luid_0x00000000_0x00009A5F_phys_0", filt))
            insts.emplace_back(0, u"luid_0x00000000_0x00009A5F_phys_0");
    } else if (gpu_enabled && (same(set, u"GPU Local Adapter Memory") || same(set, u"GPU Non Local Adapter Memory"))) {
        if (matches(u"luid_0x00000000_0x00009A5F_phys_0_part_0", filt))
            insts.emplace_back(0, u"luid_0x00000000_0x00009A5F_phys_0_part_0");
    } else if (gpu_enabled && same(set, u"GPU Process Memory")) {
        if (matches(u"pid_4_luid_0x00000000_0x00009A5F_phys_0", filt))
            insts.emplace_back(0, u"pid_4_luid_0x00000000_0x00009A5F_phys_0");
    }

    // Header (0x20 bytes): {u32 TotalSize@0, u32 FirstOffset=0x20@4, ..., u32 Status=0@0xC, ..., u32 Count@0x18, u32 Flags=0@0x1C}
    // Entry: {u32 Size@0, u32 InstanceId@4, char16_t Name[]@8} padded to 8 bytes.
    std::string out(0x20, '\0');
    auto put = [&](size_t at, u32 v) { std::memcpy(out.data() + at, &v, 4); };
    for (const auto& [id, name] : insts) {
        size_t at = out.size();
        out.resize(at + 8);
        out.append(reinterpret_cast<const char*>(name.data()), name.size() * 2);
        out.append("\0\0", 2);
        out.resize((out.size() + 7) & ~size_t{7});
        put(at, static_cast<u32>(out.size() - at));
        put(at + 4, id);
    }
    put(0x00, static_cast<u32>(out.size()));
    put(0x04, 0x20);
    put(0x0C, 0);
    put(0x18, static_cast<u32>(insts.size()));
    put(0x1C, 0);
    return out;
}

std::shared_ptr<Query> query_of(NTSTATUS& s, u64 handle) {
    auto f = ref_as<File>(handle, ObjType::File, s);
    return f && f->dev == Device::Pcw ? std::static_pointer_cast<Query>(f->state) : nullptr;
}

}  // namespace

NTSTATUS pcw_ioctl(Call& c, const std::shared_ptr<File>& f, u32 code, u64 in, u32 in_len, u64 out, u32 out_len) {
    PN_TRACE("    counter driver request %x", code);
    u64 info = 0;
    switch (code) {
        case 0x224003:    // create a query
        case 0x224023:    // register a counter set
        case 0x224033: {  // create a notifier
            if (out_len < 8) return st::BUFFER_TOO_SMALL;
            auto object = make_fd_file(-1, false, Device::Pcw);
            attach_endpoint(*object, -1);
            if (code == 0x224003) object->state = std::make_shared<Query>();
            put_word(out, handles().insert(object, 0x1F0003));
            info = 8;
            break;
        }
        case 0x224007: {  // add an item to a query: its number
            static std::atomic<u32> next{1};
            if (in_len < 0x38) return st::INVALID_PARAMETER;
            if (out_len < 4) return st::BUFFER_TOO_SMALL;
            NTSTATUS rs = st::SUCCESS;
            auto q = query_of(rs, *gp<u64>(in + 0x10));
            if (!q) return rs ? rs : st::INVALID_PARAMETER;
            auto text = [&](u32 bytes, u32 at) {
                u64 p = *gp<u64>(in + at);
                return p ? std::u16string(gp<char16_t>(p), *gp<u16>(in + bytes) / 2) : std::u16string();
            };
            Item item{next++, text(2, 0x18), text(4, 0x20), *gp<u64>(in + 0x28), *gp<u64>(in + 0x30)};
            PN_TRACE("    counters %llx of '%s' '%s'", (unsigned long long)item.mask, narrow(item.set).c_str(), narrow(item.instance).c_str());
            *gp<u32>(out) = item.id;
            std::lock_guard lk(q->mu);
            q->items.push_back(std::move(item));
            info = 4;
            break;
        }
        case 0x22400F: {  // what the reader wants to find an item's data by {item, -, query:64, user data:64}
            if (in_len < 0x18) return st::INVALID_PARAMETER;
            NTSTATUS rs = st::SUCCESS;
            auto q = query_of(rs, *gp<u64>(in + 8));
            if (!q) return rs ? rs : st::INVALID_PARAMETER;
            std::lock_guard lk(q->mu);
            for (Item& item : q->items)
                if (item.id == *gp<u32>(in)) item.user = *gp<u64>(in + 0x10);
            break;
        }
        case 0x224013: {  // collect data
            NTSTATUS rs = st::SUCCESS;
            auto q = in_len >= 8 ? query_of(rs, *gp<u64>(in)) : nullptr;
            if (!q && f->state) q = std::static_pointer_cast<Query>(f->state);
            if (!q) return rs ? rs : st::INVALID_PARAMETER;
            std::string data = collect(*q);
            bool fits = data.size() <= out_len;
            if (fits) std::memcpy(gp<void>(out), data.data(), data.size());
            else if (out && out_len >= 4) *gp<u32>(out) = static_cast<u32>(data.size());
            rs = fits ? st::SUCCESS : st::BUFFER_OVERFLOW;  // the caller comes back with this much room
            complete_io(c, c.arg(1), c.arg(4), rs, data.size());
            return rs;
        }
        case 0x224017: {  // enumerate instances: {u16 setBytes@0, u16 maskBytes@2, u32 res@4, u64 setPtr@8, u64 maskPtr@16, u64 machine@24}
            if (in_len < 0x18) return st::INVALID_PARAMETER;
            auto text = [&](u32 bytes_off, u32 ptr_off) {
                u64 p = *gp<u64>(in + ptr_off);
                return p ? std::u16string(gp<char16_t>(p), *gp<u16>(in + bytes_off) / 2) : std::u16string();
            };
            std::u16string set = text(0, 8), mask = text(2, 16);
            std::string data = enumerate_instances(set, mask);
            bool fits = data.size() <= out_len;
            if (fits) std::memcpy(gp<void>(out), data.data(), data.size());
            else if (out && out_len >= 4) *gp<u32>(out) = static_cast<u32>(data.size());
            NTSTATUS rs = fits ? st::SUCCESS : st::BUFFER_OVERFLOW;
            complete_io(c, c.arg(1), c.arg(4), rs, data.size());
            return rs;
        }
        case 0x224027:  // the next notification
            return submit_io(c, f, 0, [](NTSTATUS& rs, u64&, NTSTATUS end) { return end && (rs = end, true); });
        case 0x22403F:  // is anyone listening
            return st::NOT_FOUND;
        default: break;  // instances: none
    }
    complete_io(c, c.arg(1), c.arg(4), st::SUCCESS, info);
    return st::SUCCESS;
}

}  // namespace pn
