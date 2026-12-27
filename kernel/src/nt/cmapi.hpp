// \Device\DeviceApi\CMApi: Windows 10/11 Configuration Manager (cfgmgr32 / SetupAPI / Device Manager)
// kernel-mode PnP device tree and property provider for ChromaOS Subsystem for Windows (CSW).
#pragma once
#include "../nt.hpp"

namespace pn {

NTSTATUS cmapi_ioctl(u32 code, u64 in_buf, u32 in_len, u64 out_buf, u32 out_len, u64& info);

}  // namespace pn
