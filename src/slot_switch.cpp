// SPDX-License-Identifier: MIT
// UkeBootSwitch: Safe Qualcomm UFS A/B dual-boot slot switcher for Xiaomi Pad 7 (uke) WoA.
#define UNICODE
#define _UNICODE
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX

#include <windows.h>
#include <winioctl.h>
#include <ntddscsi.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#include "slot_switch_core.h"

namespace {

using namespace uke::slot;

bool ReadRawAt(HANDLE h, uint64_t offset, uint8_t *buf, uint32_t bytes) {
    LARGE_INTEGER li{};
    li.QuadPart = static_cast<LONGLONG>(offset);
    if (!SetFilePointerEx(h, li, nullptr, FILE_BEGIN)) {
        return false;
    }
    DWORD got = 0;
    return ReadFile(h, buf, bytes, &got, nullptr) && got == bytes;
}

bool WriteRawAt(HANDLE h, uint64_t offset, const uint8_t *buf, uint32_t bytes) {
    LARGE_INTEGER li{};
    li.QuadPart = static_cast<LONGLONG>(offset);
    if (!SetFilePointerEx(h, li, nullptr, FILE_BEGIN)) {
        return false;
    }
    DWORD wrote = 0;
    return WriteFile(h, buf, bytes, &wrote, nullptr) && wrote == bytes;
}

// Surgical GPT-metadata-only miniport IOCTL contract matching uke_ufs.sys ("UKEGPT00")
constexpr uint32_t kUkeGptCtlWriteLba    = 0x55475001U;
constexpr uint32_t kUkeGptCtlSetBootLun  = 0x55475002U;
constexpr uint32_t kUkeGptBlockBytes     = 4096U;
constexpr uint32_t kUkeGptMaxBlocks      = 4U;

struct UkeUfsGptWriteHdr {
    uint32_t lun;
    uint32_t blockCount;
    uint64_t startLba;
    uint32_t outScsiStatus;
    uint32_t outReserved;
};

struct UkeUfsGptBootLunReq {
    uint32_t bootLunEn;
    uint32_t outReserved;
};

struct DiskScsiAddr {
    bool    valid = false;
    uint8_t portNumber = 0;
    uint8_t lun = 0;
};

DiskScsiAddr QueryDiskScsiAddr(int diskNum) {
    DiskScsiAddr out{};
    std::wstring path = L"\\\\.\\PhysicalDrive" + std::to_wstring(diskNum);
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        return out;
    }
    SCSI_ADDRESS sa{};
    sa.Length = sizeof(sa);
    DWORD ret = 0;
    if (DeviceIoControl(h, IOCTL_SCSI_GET_ADDRESS, nullptr, 0, &sa, sizeof(sa), &ret, nullptr)) {
        out.valid = true;
        out.portNumber = sa.PortNumber;
        out.lun = sa.Lun;
    }
    CloseHandle(h);
    return out;
}

bool SendUkeGptWriteLbas(
    uint8_t scsiPort,
    uint8_t lun,
    uint64_t startLba,
    const uint8_t *data,
    uint32_t bytes,
    std::string &errOut
) {
    if ((bytes % kUkeGptBlockBytes) != 0 || bytes == 0) {
        errOut = "GPT write buffer must be a non-zero multiple of 4096 bytes";
        return false;
    }
    std::wstring scsiPath = L"\\\\.\\Scsi" + std::to_wstring(scsiPort) + L":";
    HANDLE h = CreateFileW(
        scsiPath.c_str(),
        GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr,
        OPEN_EXISTING,
        0,
        nullptr
    );
    if (h == INVALID_HANDLE_VALUE) {
        errOut = "Open Scsi" + std::to_string(scsiPort) + ": failed (winerr=" + std::to_string(GetLastError()) + ")";
        return false;
    }

    uint32_t totalBlocks = bytes / kUkeGptBlockBytes;
    uint32_t done = 0;
    while (done < totalBlocks) {
        uint32_t chunk = (std::min)(kUkeGptMaxBlocks, totalBlocks - done);
        uint32_t payloadLen = static_cast<uint32_t>(sizeof(UkeUfsGptWriteHdr)) + chunk * kUkeGptBlockBytes;
        std::vector<uint8_t> ioBuf(sizeof(SRB_IO_CONTROL) + payloadLen, 0);

        auto *sic = reinterpret_cast<SRB_IO_CONTROL *>(ioBuf.data());
        sic->HeaderLength = sizeof(SRB_IO_CONTROL);
        std::memcpy(sic->Signature, "UKEGPT00", 8);
        sic->Timeout = 10;
        sic->ControlCode = kUkeGptCtlWriteLba;
        sic->ReturnCode = 0xFFFFFFFFU;
        sic->Length = payloadLen;

        auto *gh = reinterpret_cast<UkeUfsGptWriteHdr *>(ioBuf.data() + sizeof(SRB_IO_CONTROL));
        gh->lun = lun;
        gh->blockCount = chunk;
        gh->startLba = startLba + done;
        std::memcpy(
            ioBuf.data() + sizeof(SRB_IO_CONTROL) + sizeof(UkeUfsGptWriteHdr),
            data + static_cast<size_t>(done) * kUkeGptBlockBytes,
            static_cast<size_t>(chunk) * kUkeGptBlockBytes
        );

        DWORD ret = 0;
        if (!DeviceIoControl(
                h,
                IOCTL_SCSI_MINIPORT,
                ioBuf.data(),
                static_cast<DWORD>(ioBuf.size()),
                ioBuf.data(),
                static_cast<DWORD>(ioBuf.size()),
                &ret,
                nullptr)) {
            DWORD werr = GetLastError();
            CloseHandle(h);
            errOut = "IOCTL_SCSI_MINIPORT(UKEGPT00) failed on LUN" + std::to_string(lun) +
                     " LBA " + std::to_string(startLba + done) + " (winerr=" + std::to_string(werr) + ")";
            return false;
        }
        if (sic->ReturnCode != 0) {
            uint32_t rc = sic->ReturnCode;
            uint32_t scsiSt = gh->outScsiStatus;
            CloseHandle(h);
            errOut = "UKEGPT00 WriteLba returned rc=" + std::to_string(rc) +
                     " scsi=0x" + std::to_string(scsiSt) + " on LUN" + std::to_string(lun) +
                     " LBA " + std::to_string(startLba + done);
            return false;
        }
        done += chunk;
    }

    CloseHandle(h);
    return true;
}

bool SendUkeSetBootLunEn(uint8_t scsiPort, uint32_t bootLunEn, std::string &errOut) {
    std::wstring scsiPath = L"\\\\.\\Scsi" + std::to_wstring(scsiPort) + L":";
    HANDLE h = CreateFileW(
        scsiPath.c_str(),
        GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr,
        OPEN_EXISTING,
        0,
        nullptr
    );
    if (h == INVALID_HANDLE_VALUE) {
        errOut = "Open Scsi" + std::to_string(scsiPort) + ": failed (winerr=" + std::to_string(GetLastError()) + ")";
        return false;
    }

    std::vector<uint8_t> ioBuf(sizeof(SRB_IO_CONTROL) + sizeof(UkeUfsGptBootLunReq), 0);
    auto *sic = reinterpret_cast<SRB_IO_CONTROL *>(ioBuf.data());
    sic->HeaderLength = sizeof(SRB_IO_CONTROL);
    std::memcpy(sic->Signature, "UKEGPT00", 8);
    sic->Timeout = 10;
    sic->ControlCode = kUkeGptCtlSetBootLun;
    sic->ReturnCode = 0xFFFFFFFFU;
    sic->Length = sizeof(UkeUfsGptBootLunReq);

    auto *req = reinterpret_cast<UkeUfsGptBootLunReq *>(ioBuf.data() + sizeof(SRB_IO_CONTROL));
    req->bootLunEn = bootLunEn;

    DWORD ret = 0;
    bool ok = DeviceIoControl(
        h,
        IOCTL_SCSI_MINIPORT,
        ioBuf.data(),
        static_cast<DWORD>(ioBuf.size()),
        ioBuf.data(),
        static_cast<DWORD>(ioBuf.size()),
        &ret,
        nullptr
    ) != FALSE;
    DWORD werr = GetLastError();
    uint32_t rc = sic->ReturnCode;
    CloseHandle(h);
    if (!ok || rc != 0) {
        errOut = "UKEGPT00 SetBootLunEn(" + std::to_string(bootLunEn) + ") failed (ok=" +
                 std::to_string(ok ? 1 : 0) + ", rc=" + std::to_string(rc) + ", winerr=" + std::to_string(werr) + ")";
        return false;
    }
    return true;
}

bool LoadDiskGpt(int diskNum, DiskGptImage &outImg) {
    std::wstring path = L"\\\\.\\PhysicalDrive" + std::to_wstring(diskNum);
    HANDLE h = CreateFileW(
        path.c_str(),
        GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr,
        OPEN_EXISTING,
        0,
        nullptr
    );
    if (h == INVALID_HANDLE_VALUE) {
        return false;
    }

    DISK_GEOMETRY_EX geom{};
    DWORD bytesRet = 0;
    uint32_t secSize = 4096;
    if (DeviceIoControl(h, IOCTL_DISK_GET_DRIVE_GEOMETRY_EX, nullptr, 0, &geom, sizeof(geom), &bytesRet, nullptr)) {
        if (geom.Geometry.BytesPerSector == 512 || geom.Geometry.BytesPerSector == 4096) {
            secSize = geom.Geometry.BytesPerSector;
        }
    }

    std::vector<uint8_t> hdrBuf(secSize, 0);
    if (!ReadRawAt(h, secSize, hdrBuf.data(), secSize)) {
        CloseHandle(h);
        return false;
    }

    GptHeader pHdr{};
    std::memcpy(&pHdr, hdrBuf.data(), sizeof(pHdr));
    if (pHdr.signature != kGptSignature) {
        // Fallback probe at LBA 1 with 512-byte sectors if geometry lied
        if (secSize != 512) {
            secSize = 512;
            hdrBuf.assign(secSize, 0);
            if (!ReadRawAt(h, secSize, hdrBuf.data(), secSize)) {
                CloseHandle(h);
                return false;
            }
            std::memcpy(&pHdr, hdrBuf.data(), sizeof(pHdr));
        }
        if (pHdr.signature != kGptSignature) {
            CloseHandle(h);
            return false;
        }
    }

    if (pHdr.numPartitionEntries == 0 || pHdr.numPartitionEntries > 512 ||
        pHdr.sizeOfPartitionEntry < sizeof(GptEntry) || pHdr.sizeOfPartitionEntry > 512) {
        CloseHandle(h);
        return false;
    }

    size_t arrayBytes = static_cast<size_t>(pHdr.numPartitionEntries) * static_cast<size_t>(pHdr.sizeOfPartitionEntry);
    size_t alignedBytes = ((arrayBytes + secSize - 1) / secSize) * secSize;

    std::vector<uint8_t> pEntries(alignedBytes, 0);
    if (!ReadRawAt(h, pHdr.partitionEntryLba * secSize, pEntries.data(), static_cast<uint32_t>(alignedBytes))) {
        CloseHandle(h);
        return false;
    }

    std::vector<uint8_t> bHdrBuf(secSize, 0);
    if (!ReadRawAt(h, pHdr.alternateLba * secSize, bHdrBuf.data(), secSize)) {
        CloseHandle(h);
        return false;
    }
    GptHeader bHdr{};
    std::memcpy(&bHdr, bHdrBuf.data(), sizeof(bHdr));

    std::vector<uint8_t> bEntries(alignedBytes, 0);
    if (!ReadRawAt(h, bHdr.partitionEntryLba * secSize, bEntries.data(), static_cast<uint32_t>(alignedBytes))) {
        CloseHandle(h);
        return false;
    }

    CloseHandle(h);

    outImg.diskNumber = diskNum;
    outImg.sectorSize = secSize;
    outImg.primaryHdrSector = std::move(hdrBuf);
    outImg.primaryEntries = std::move(pEntries);
    outImg.backupHdrSector = std::move(bHdrBuf);
    outImg.backupEntries = std::move(bEntries);
    outImg.primaryHdr = pHdr;
    outImg.backupHdr = bHdr;
    outImg.dirty = false;

    std::string err;
    return ValidateGptImage(outImg, err);
}

std::string DescribeBootPayload(int diskNum, uint64_t firstLba, uint32_t secSize) {
    std::wstring path = L"\\\\.\\PhysicalDrive" + std::to_wstring(diskNum);
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        return "unreadable";
    }
    std::vector<uint8_t> sec(secSize, 0);
    bool ok = ReadRawAt(h, firstLba * secSize, sec.data(), secSize);
    CloseHandle(h);
    if (!ok || sec.size() < 64) {
        return "read-error";
    }
    if (std::memcmp(sec.data(), "ANDROID!", 8) != 0) {
        return "non-android-header";
    }
    uint32_t kernelSize = 0;
    uint32_t ramdiskSize = 0;
    uint32_t hdrVer = 0;
    std::memcpy(&kernelSize, sec.data() + 8, 4);
    std::memcpy(&ramdiskSize, sec.data() + 12, 4);
    std::memcpy(&hdrVer, sec.data() + 40, 4);

    char buf[128];
    const char *kind = (kernelSize > 0 && kernelSize < 8U * 1024U * 1024U)
        ? "UEFI/SmallPayload"
        : ((kernelSize >= 16U * 1024U * 1024U) ? "AndroidKernel" : "Unknown");
    std::snprintf(buf, sizeof(buf), "%s (hdr_v%u, kernel=%u KB, ramdisk=%u KB)",
                  kind, hdrVer, kernelSize / 1024U, ramdiskSize / 1024U);
    return buf;
}

bool SaveBackupSnapshot(const std::vector<DiskGptImage> &disks) {
    std::error_code ec;
    std::filesystem::path dir(R"(C:\ProgramData\UkeWoA\gpt-backup)");
    std::filesystem::create_directories(dir, ec);
    if (ec) {
        return false;
    }
    for (const auto &d : disks) {
        if (!d.dirty) {
            continue;
        }
        std::string base = "disk" + std::to_string(d.diskNumber) + "_before_switch";
        std::ofstream fHdr(dir / (base + "_primary_hdr.bin"), std::ios::binary);
        std::ofstream fEnt(dir / (base + "_primary_entries.bin"), std::ios::binary);
        if (!fHdr || !fEnt) {
            return false;
        }
        fHdr.write(reinterpret_cast<const char *>(d.primaryHdrSector.data()), static_cast<std::streamsize>(d.primaryHdrSector.size()));
        fEnt.write(reinterpret_cast<const char *>(d.primaryEntries.data()), static_cast<std::streamsize>(d.primaryEntries.size()));
    }
    return true;
}

bool WriteDiskGpt(const DiskGptImage &img, std::string &errOut) {
    if (!ValidateGptImage(img, errOut)) {
        return false;
    }

    // Prefer surgical UKEGPT00 miniport IOCTL (works while LUN1..5 remain Read-Only & LUN0 write-window stays intact).
    DiskScsiAddr sa = QueryDiskScsiAddr(img.diskNumber);
    bool wroteViaMiniport = false;
    if (sa.valid && img.sectorSize == kUkeGptBlockBytes) {
        std::string mpErr;
        if (SendUkeGptWriteLbas(sa.portNumber, sa.lun, img.backupHdr.partitionEntryLba,
                                img.backupEntries.data(), static_cast<uint32_t>(img.backupEntries.size()), mpErr) &&
            SendUkeGptWriteLbas(sa.portNumber, sa.lun, img.primaryHdr.alternateLba,
                                img.backupHdrSector.data(), static_cast<uint32_t>(img.backupHdrSector.size()), mpErr) &&
            SendUkeGptWriteLbas(sa.portNumber, sa.lun, img.primaryHdr.partitionEntryLba,
                                img.primaryEntries.data(), static_cast<uint32_t>(img.primaryEntries.size()), mpErr) &&
            SendUkeGptWriteLbas(sa.portNumber, sa.lun, 1ULL,
                                img.primaryHdrSector.data(), static_cast<uint32_t>(img.primaryHdrSector.size()), mpErr)) {
            wroteViaMiniport = true;
        } else {
            errOut = mpErr;
        }
    }

    if (!wroteViaMiniport) {
        std::wstring path = L"\\\\.\\PhysicalDrive" + std::to_wstring(img.diskNumber);
        HANDLE h = CreateFileW(
            path.c_str(),
            GENERIC_READ | GENERIC_WRITE,
            FILE_SHARE_READ | FILE_SHARE_WRITE,
            nullptr,
            OPEN_EXISTING,
            FILE_FLAG_WRITE_THROUGH,
            nullptr
        );
        if (h == INVALID_HANDLE_VALUE) {
            if (errOut.empty()) {
                errOut = "CreateFileW(WRITE) failed on Disk" + std::to_string(img.diskNumber) +
                         " (winerr=" + std::to_string(GetLastError()) + ", run as Administrator)";
            }
            return false;
        }

        // Crash-safe order: Backup Entries -> Backup Header -> Flush -> Primary Entries -> Primary Header -> Flush
        bool ok = WriteRawAt(h, img.backupHdr.partitionEntryLba * img.sectorSize,
                             img.backupEntries.data(), static_cast<uint32_t>(img.backupEntries.size())) &&
                  WriteRawAt(h, img.primaryHdr.alternateLba * img.sectorSize,
                             img.backupHdrSector.data(), static_cast<uint32_t>(img.backupHdrSector.size())) &&
                  FlushFileBuffers(h) &&
                  WriteRawAt(h, img.primaryHdr.partitionEntryLba * img.sectorSize,
                             img.primaryEntries.data(), static_cast<uint32_t>(img.primaryEntries.size())) &&
                  WriteRawAt(h, static_cast<uint64_t>(img.sectorSize),
                             img.primaryHdrSector.data(), static_cast<uint32_t>(img.primaryHdrSector.size())) &&
                  FlushFileBuffers(h);

        DWORD lastErr = GetLastError();
        CloseHandle(h);
        if (!ok) {
            errOut = "GPT write failed on Disk" + std::to_string(img.diskNumber) +
                     " (raw winerr=" + std::to_string(lastErr) +
                     (errOut.empty() ? "" : ("; miniport: " + errOut)) + ")";
            return false;
        }
    }

    // Read-back verification
    DiskGptImage verify{};
    if (!LoadDiskGpt(img.diskNumber, verify)) {
        errOut = "Read-back GPT validation failed on Disk" + std::to_string(img.diskNumber);
        return false;
    }
    if (verify.primaryHdr.headerCrc32 != img.primaryHdr.headerCrc32 ||
        verify.backupHdr.headerCrc32 != img.backupHdr.headerCrc32 ||
        verify.primaryHdr.partitionEntryArrayCrc32 != img.primaryHdr.partitionEntryArrayCrc32) {
        errOut = "Read-back GPT CRC32 mismatch on Disk" + std::to_string(img.diskNumber);
        return false;
    }
    return true;
}

bool TriggerCleanReboot() {
    HANDLE tok = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &tok)) {
        return false;
    }
    TOKEN_PRIVILEGES tp{};
    LUID luid{};
    bool ok = LookupPrivilegeValueW(nullptr, SE_SHUTDOWN_NAME, &luid) != FALSE;
    if (ok) {
        tp.PrivilegeCount = 1;
        tp.Privileges[0].Luid = luid;
        tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
        AdjustTokenPrivileges(tok, FALSE, &tp, sizeof(tp), nullptr, nullptr);
        ok = (GetLastError() == ERROR_SUCCESS);
    }
    CloseHandle(tok);
    if (!ok) {
        return false;
    }
    return InitiateSystemShutdownExW(
        nullptr,
        nullptr,
        0,
        FALSE,
        TRUE,
        SHTDN_REASON_MAJOR_OTHER | SHTDN_REASON_MINOR_RECONFIG | SHTDN_REASON_FLAG_PLANNED
    ) != FALSE;
}

void PrintStatus(const std::vector<DiskGptImage> &disks) {
    SlotStatus st = QuerySlotStatus(disks);
    if (!st.valid) {
        std::cout << "ERROR: Could not find paired boot_a/boot_b GPT partitions.\n";
        return;
    }
    auto fmtSlot = [](const char *name, uint64_t attr) {
        uint64_t a = (attr >> 48) & 0xFFFFU;
        std::printf("  %-8s attr=0x%04llX  prio=%llu active=%llu retry=%llu successful=%llu unboot=%llu\n",
                    name,
                    static_cast<unsigned long long>(a),
                    static_cast<unsigned long long>(a & 0x3U),
                    static_cast<unsigned long long>((a >> 2) & 0x1U),
                    static_cast<unsigned long long>((a >> 3) & 0x7U),
                    static_cast<unsigned long long>((a >> 6) & 0x1U),
                    static_cast<unsigned long long>((a >> 7) & 0x1U));
    };
    std::printf("Active Slot : %c (Disk%d, sector=%u)\n", st.activeSlot, st.bootDisk, st.bootSectorSize);
    fmtSlot("boot_a", st.bootAAttr);
    std::printf("    payload : %s\n", DescribeBootPayload(st.bootDisk, st.bootAFirstLba, st.bootSectorSize).c_str());
    fmtSlot("boot_b", st.bootBAttr);
    std::printf("    payload : %s\n", DescribeBootPayload(st.bootDisk, st.bootBFirstLba, st.bootSectorSize).c_str());
}

void PrintUsage() {
    std::cout << "UkeBootSwitch - Qualcomm UFS A/B dual-boot slot switcher (Xiaomi Pad 7 / uke)\n"
              << "Usage:\n"
              << "  UkeBootSwitch.exe status\n"
              << "  UkeBootSwitch.exe dry-run switch-a | switch-b\n"
              << "  UkeBootSwitch.exe switch-a [--reboot]\n"
              << "  UkeBootSwitch.exe switch-b [--reboot]\n"
              << "  UkeBootSwitch.exe mark-successful\n";
}

} // namespace

int wmain(int argc, wchar_t **argv) {
    if (argc < 2) {
        PrintUsage();
        return 1;
    }

    std::vector<DiskGptImage> disks;
    for (int d = 0; d < 16; ++d) {
        DiskGptImage img{};
        if (LoadDiskGpt(d, img)) {
            disks.push_back(std::move(img));
        }
    }
    if (disks.empty()) {
        std::cerr << "ERROR: No valid GPT disks readable (run as Administrator).\n";
        return 2;
    }

    std::wstring cmd = argv[1];
    if (cmd == L"status") {
        PrintStatus(disks);
        return 0;
    }

    if (cmd == L"mark-successful") {
        SlotStatus st = QuerySlotStatus(disks);
        if (!st.valid || (st.activeSlot != 'a' && st.activeSlot != 'b')) {
            std::cerr << "ERROR: Active boot slot unknown.\n";
            return 3;
        }
        std::string err;
        if (!MarkSlotSuccessful(disks, st.activeSlot, err)) {
            std::cerr << "ERROR: " << err << "\n";
            return 4;
        }
        for (const auto &d : disks) {
            if (d.dirty && !WriteDiskGpt(d, err)) {
                std::cerr << "ERROR: " << err << "\n";
                return 5;
            }
        }
        std::cout << "OK: Slot " << st.activeSlot << " marked Successful=1, Retry=7.\n";
        return 0;
    }

    bool dryRun = false;
    std::wstring action = cmd;
    int flagStart = 2;
    if (cmd == L"dry-run") {
        if (argc < 3) {
            PrintUsage();
            return 1;
        }
        dryRun = true;
        action = argv[2];
        flagStart = 3;
    }

    char targetSlot = 0;
    if (action == L"switch-a") {
        targetSlot = 'a';
    } else if (action == L"switch-b") {
        targetSlot = 'b';
    } else {
        PrintUsage();
        return 1;
    }

    bool doReboot = false;
    for (int i = flagStart; i < argc; ++i) {
        if (std::wstring(argv[i]) == L"--reboot") {
            doReboot = true;
        }
    }

    std::vector<DiskGptImage> beforeSnapshot = disks;
    std::vector<std::string> auditLog;
    std::string err;
    if (!ApplyQualcommSlotSwitch(disks, targetSlot, auditLog, err)) {
        std::cerr << "ERROR: " << err << "\n";
        return 6;
    }

    for (const auto &line : auditLog) {
        std::cout << "  " << line << "\n";
    }
    if (dryRun) {
        std::cout << "DRY-RUN OK (no bytes written). Resulting simulated state:\n";
        PrintStatus(disks);
        return 0;
    }

    for (size_t i = 0; i < disks.size(); ++i) {
        beforeSnapshot[i].dirty = disks[i].dirty;
    }
    (void)SaveBackupSnapshot(beforeSnapshot);

    for (const auto &d : disks) {
        if (d.dirty) {
            if (!WriteDiskGpt(d, err)) {
                std::cerr << "ERROR: " << err << "\n";
                return 7;
            }
            std::cout << "WRITTEN & VERIFIED Disk" << d.diskNumber
                      << " (hdr_crc=0x" << std::hex << d.primaryHdr.headerCrc32 << std::dec << ")\n";
        }
    }

    // Also update UFS bBootLunEn (1 = Boot LUN A, 2 = Boot LUN B) to match Qualcomm bootctrl HAL.
    {
        SlotStatus afterSt = QuerySlotStatus(disks);
        if (afterSt.valid) {
            DiskScsiAddr sa = QueryDiskScsiAddr(afterSt.bootDisk);
            if (sa.valid) {
                uint32_t bootLun = (targetSlot == 'a') ? 1U : 2U;
                std::string blErr;
                if (SendUkeSetBootLunEn(sa.portNumber, bootLun, blErr)) {
                    std::cout << "UPDATED UFS bBootLunEn -> " << bootLun << "\n";
                } else {
                    std::cout << "NOTE: bBootLunEn update skipped (" << blErr << ")\n";
                }
            }
        }
    }

    std::cout << "SWITCH OK -> Slot " << targetSlot << "\n";
    PrintStatus(disks);

    if (doReboot) {
        std::cout << "Initiating clean system reboot...\n";
        if (!TriggerCleanReboot()) {
            std::cerr << "WARNING: Reboot API failed (winerr=" << GetLastError() << "); please reboot manually.\n";
            return 8;
        }
    }
    return 0;
}
