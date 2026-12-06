// SPDX-License-Identifier: MIT
// Pure Qualcomm UFS A/B GPT slot-switching logic (CRC32, Type GUID swap, A/B attributes).
// No Win32 dependencies so all GPT mutations are exhaustively unit-tested offline.
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace uke::slot {

inline constexpr uint64_t kGptSignature = 0x5452415020494645ULL; // "EFI PART"
inline constexpr uint32_t kGptHeaderMinSize = 92U;

// Qualcomm A/B GPT attribute bit layout (bits 48..63 of GPT PartitionEntry::Attributes)
inline constexpr uint64_t kAttrPriorityMask = 0x0003ULL << 48;
inline constexpr uint64_t kAttrActiveBit    = 0x0004ULL << 48;
inline constexpr uint64_t kAttrRetryMask    = 0x0038ULL << 48;
inline constexpr uint64_t kAttrSuccessBit   = 0x0040ULL << 48;
inline constexpr uint64_t kAttrUnbootBit    = 0x0080ULL << 48;
inline constexpr uint64_t kAttrBootByteMask = 0x00FFULL << 48;
inline constexpr uint64_t kAttrSwapPairMask = kAttrActiveBit | kAttrSuccessBit; // 0x0044 << 48

// Priority=3, Active=1, Retry=7, Successful=1, Unbootable=0
inline constexpr uint64_t kAttrBootActiveGood   = 0x007FULL << 48;
// Priority=2, Active=0, Retry=7, Successful=1, Unbootable=0
inline constexpr uint64_t kAttrBootInactiveGood = 0x007AULL << 48;

#pragma pack(push, 1)
struct GptHeader {
    uint64_t signature;
    uint32_t revision;
    uint32_t headerSize;
    uint32_t headerCrc32;
    uint32_t reserved;
    uint64_t myLba;
    uint64_t alternateLba;
    uint64_t firstUsableLba;
    uint64_t lastUsableLba;
    uint8_t  diskGuid[16];
    uint64_t partitionEntryLba;
    uint32_t numPartitionEntries;
    uint32_t sizeOfPartitionEntry;
    uint32_t partitionEntryArrayCrc32;
};

struct GptEntry {
    uint8_t  typeGuid[16];
    uint8_t  uniqueGuid[16];
    uint64_t firstLba;
    uint64_t lastLba;
    uint64_t attributes;
    uint16_t name[36];
};
#pragma pack(pop)

static_assert(sizeof(GptHeader) == 92, "GptHeader must be 92 bytes");
static_assert(sizeof(GptEntry) == 128, "GptEntry must be 128 bytes");

struct DiskGptImage {
    int                  diskNumber = -1;
    uint32_t             sectorSize = 4096;
    std::vector<uint8_t> primaryHdrSector; // 1 sector at LBA 1
    std::vector<uint8_t> primaryEntries;   // sector-aligned at primaryHdr.partitionEntryLba
    std::vector<uint8_t> backupHdrSector;  // 1 sector at primaryHdr.alternateLba
    std::vector<uint8_t> backupEntries;    // sector-aligned at backupHdr.partitionEntryLba
    GptHeader            primaryHdr{};
    GptHeader            backupHdr{};
    bool                 dirty = false;
};

struct SlotStatus {
    bool     valid = false;
    char     activeSlot = '?'; // 'a', 'b', or '?'
    int      bootDisk = -1;
    uint64_t bootAAttr = 0;
    uint64_t bootBAttr = 0;
    uint64_t bootAFirstLba = 0;
    uint64_t bootALastLba = 0;
    uint64_t bootBFirstLba = 0;
    uint64_t bootBLastLba = 0;
    uint32_t bootSectorSize = 4096;
};

inline uint32_t ComputeCrc32(const uint8_t *data, size_t len) {
    uint32_t crc = 0xFFFFFFFFU;
    for (size_t i = 0; i < len; ++i) {
        crc ^= static_cast<uint32_t>(data[i]);
        for (int b = 0; b < 8; ++b) {
            crc = (crc & 1U) ? ((crc >> 1) ^ 0xEDB88320U) : (crc >> 1);
        }
    }
    return ~crc;
}

inline uint32_t ComputeHeaderCrc32(const std::vector<uint8_t> &hdrSector, uint32_t headerSize) {
    if (headerSize < kGptHeaderMinSize || headerSize > hdrSector.size()) {
        return 0;
    }
    std::vector<uint8_t> copy(hdrSector.begin(), hdrSector.begin() + static_cast<std::ptrdiff_t>(headerSize));
    std::memset(copy.data() + 16, 0, 4); // zero headerCrc32 field
    return ComputeCrc32(copy.data(), copy.size());
}

inline std::string ReadEntryNameAscii(const GptEntry &e) {
    std::string out;
    out.reserve(36);
    for (int i = 0; i < 36; ++i) {
        uint16_t ch = e.name[i];
        if (ch == 0) {
            break;
        }
        out.push_back((ch < 128U) ? static_cast<char>(ch) : '?');
    }
    return out;
}

inline bool IsZeroGuid(const uint8_t guid[16]) {
    for (int i = 0; i < 16; ++i) {
        if (guid[i] != 0) {
            return false;
        }
    }
    return true;
}

inline GptEntry *GetEntryPtr(std::vector<uint8_t> &entriesBuf, uint32_t entrySize, uint32_t index) {
    size_t off = static_cast<size_t>(index) * static_cast<size_t>(entrySize);
    if (entrySize < sizeof(GptEntry) || off + sizeof(GptEntry) > entriesBuf.size()) {
        return nullptr;
    }
    return reinterpret_cast<GptEntry *>(entriesBuf.data() + off);
}

inline const GptEntry *GetEntryPtr(const std::vector<uint8_t> &entriesBuf, uint32_t entrySize, uint32_t index) {
    size_t off = static_cast<size_t>(index) * static_cast<size_t>(entrySize);
    if (entrySize < sizeof(GptEntry) || off + sizeof(GptEntry) > entriesBuf.size()) {
        return nullptr;
    }
    return reinterpret_cast<const GptEntry *>(entriesBuf.data() + off);
}

inline bool ValidateGptImage(const DiskGptImage &img, std::string &errOut) {
    if (img.sectorSize != 512 && img.sectorSize != 4096) {
        errOut = "Unsupported sector size";
        return false;
    }
    if (img.primaryHdrSector.size() != img.sectorSize || img.backupHdrSector.size() != img.sectorSize) {
        errOut = "Header sector buffer size mismatch";
        return false;
    }

    GptHeader pHdr{};
    GptHeader bHdr{};
    std::memcpy(&pHdr, img.primaryHdrSector.data(), sizeof(pHdr));
    std::memcpy(&bHdr, img.backupHdrSector.data(), sizeof(bHdr));

    if (pHdr.signature != kGptSignature || bHdr.signature != kGptSignature) {
        errOut = "Missing EFI PART signature";
        return false;
    }
    if (pHdr.headerSize < kGptHeaderMinSize || pHdr.headerSize > img.sectorSize ||
        bHdr.headerSize < kGptHeaderMinSize || bHdr.headerSize > img.sectorSize) {
        errOut = "Invalid GPT headerSize";
        return false;
    }
    if (std::memcmp(pHdr.diskGuid, bHdr.diskGuid, 16) != 0) {
        errOut = "Primary/backup DiskGUID mismatch";
        return false;
    }
    if (pHdr.numPartitionEntries == 0 || pHdr.numPartitionEntries > 512 ||
        pHdr.sizeOfPartitionEntry < sizeof(GptEntry) ||
        pHdr.numPartitionEntries != bHdr.numPartitionEntries ||
        pHdr.sizeOfPartitionEntry != bHdr.sizeOfPartitionEntry) {
        errOut = "Invalid or mismatched GPT partition entry geometry";
        return false;
    }

    size_t arrayBytes = static_cast<size_t>(pHdr.numPartitionEntries) * static_cast<size_t>(pHdr.sizeOfPartitionEntry);
    if (img.primaryEntries.size() < arrayBytes || img.backupEntries.size() < arrayBytes) {
        errOut = "Partition entry buffer too small";
        return false;
    }

    uint32_t pHdrCrc = ComputeHeaderCrc32(img.primaryHdrSector, pHdr.headerSize);
    if (pHdrCrc != pHdr.headerCrc32) {
        errOut = "Primary GPT header CRC32 mismatch";
        return false;
    }
    uint32_t bHdrCrc = ComputeHeaderCrc32(img.backupHdrSector, bHdr.headerSize);
    if (bHdrCrc != bHdr.headerCrc32) {
        errOut = "Backup GPT header CRC32 mismatch";
        return false;
    }

    uint32_t pArrCrc = ComputeCrc32(img.primaryEntries.data(), arrayBytes);
    if (pArrCrc != pHdr.partitionEntryArrayCrc32) {
        errOut = "Primary GPT entry array CRC32 mismatch";
        return false;
    }
    uint32_t bArrCrc = ComputeCrc32(img.backupEntries.data(), arrayBytes);
    if (bArrCrc != bHdr.partitionEntryArrayCrc32) {
        errOut = "Backup GPT entry array CRC32 mismatch";
        return false;
    }
    if (pArrCrc != bArrCrc) {
        errOut = "Primary and backup GPT partition arrays differ";
        return false;
    }
    return true;
}

inline void RefreshGptChecksumsAndMirrorBackup(DiskGptImage &img) {
    GptHeader pHdr{};
    GptHeader bHdr{};
    std::memcpy(&pHdr, img.primaryHdrSector.data(), sizeof(pHdr));
    std::memcpy(&bHdr, img.backupHdrSector.data(), sizeof(bHdr));

    size_t arrayBytes = static_cast<size_t>(pHdr.numPartitionEntries) * static_cast<size_t>(pHdr.sizeOfPartitionEntry);
    std::memcpy(img.backupEntries.data(), img.primaryEntries.data(), arrayBytes);

    uint32_t arrCrc = ComputeCrc32(img.primaryEntries.data(), arrayBytes);
    pHdr.partitionEntryArrayCrc32 = arrCrc;
    bHdr.partitionEntryArrayCrc32 = arrCrc;

    pHdr.headerCrc32 = 0;
    std::memcpy(img.primaryHdrSector.data(), &pHdr, sizeof(pHdr));
    pHdr.headerCrc32 = ComputeHeaderCrc32(img.primaryHdrSector, pHdr.headerSize);
    std::memcpy(img.primaryHdrSector.data(), &pHdr, sizeof(pHdr));

    bHdr.headerCrc32 = 0;
    std::memcpy(img.backupHdrSector.data(), &bHdr, sizeof(bHdr));
    bHdr.headerCrc32 = ComputeHeaderCrc32(img.backupHdrSector, bHdr.headerSize);
    std::memcpy(img.backupHdrSector.data(), &bHdr, sizeof(bHdr));

    img.primaryHdr = pHdr;
    img.backupHdr = bHdr;
}

inline SlotStatus QuerySlotStatus(const std::vector<DiskGptImage> &disks) {
    SlotStatus st{};
    for (const auto &d : disks) {
        bool hasA = false;
        bool hasB = false;
        GptEntry entA{};
        GptEntry entB{};
        for (uint32_t i = 0; i < d.primaryHdr.numPartitionEntries; ++i) {
            const GptEntry *e = GetEntryPtr(d.primaryEntries, d.primaryHdr.sizeOfPartitionEntry, i);
            if (!e || IsZeroGuid(e->typeGuid)) {
                continue;
            }
            std::string name = ReadEntryNameAscii(*e);
            if (name == "boot_a") {
                hasA = true;
                entA = *e;
            } else if (name == "boot_b") {
                hasB = true;
                entB = *e;
            }
        }
        if (hasA && hasB) {
            st.valid = true;
            st.bootDisk = d.diskNumber;
            st.bootSectorSize = d.sectorSize;
            st.bootAAttr = entA.attributes;
            st.bootBAttr = entB.attributes;
            st.bootAFirstLba = entA.firstLba;
            st.bootALastLba = entA.lastLba;
            st.bootBFirstLba = entB.firstLba;
            st.bootBLastLba = entB.lastLba;

            bool aAct = (entA.attributes & kAttrActiveBit) != 0;
            bool bAct = (entB.attributes & kAttrActiveBit) != 0;
            uint64_t aPrio = (entA.attributes & kAttrPriorityMask) >> 48;
            uint64_t bPrio = (entB.attributes & kAttrPriorityMask) >> 48;
            if (aAct && !bAct) {
                st.activeSlot = 'a';
            } else if (bAct && !aAct) {
                st.activeSlot = 'b';
            } else if (aPrio > bPrio) {
                st.activeSlot = 'a';
            } else if (bPrio > aPrio) {
                st.activeSlot = 'b';
            }
            return st;
        }
    }
    return st;
}

inline bool MarkSlotSuccessful(std::vector<DiskGptImage> &disks, char slot, std::string &errOut) {
    if (slot != 'a' && slot != 'b') {
        errOut = "Slot must be 'a' or 'b'";
        return false;
    }
    const std::string targetBoot = (slot == 'a') ? "boot_a" : "boot_b";

    for (auto &d : disks) {
        if (!ValidateGptImage(d, errOut)) {
            return false;
        }
        for (uint32_t i = 0; i < d.primaryHdr.numPartitionEntries; ++i) {
            GptEntry *e = GetEntryPtr(d.primaryEntries, d.primaryHdr.sizeOfPartitionEntry, i);
            if (!e || IsZeroGuid(e->typeGuid)) {
                continue;
            }
            if (ReadEntryNameAscii(*e) == targetBoot) {
                uint64_t newAttr = (e->attributes & ~(kAttrRetryMask | kAttrUnbootBit)) |
                                   kAttrRetryMask | kAttrSuccessBit;
                if (newAttr != e->attributes) {
                    e->attributes = newAttr;
                    RefreshGptChecksumsAndMirrorBackup(d);
                    d.dirty = true;
                }
                return true;
            }
        }
    }
    errOut = "Target boot partition not found";
    return false;
}

inline bool ApplyQualcommSlotSwitch(
    std::vector<DiskGptImage> &disks,
    char targetSlot,
    std::vector<std::string> &auditLog,
    std::string &errOut
) {
    if (targetSlot != 'a' && targetSlot != 'b') {
        errOut = "Target slot must be 'a' or 'b'";
        return false;
    }

    for (const auto &d : disks) {
        if (!ValidateGptImage(d, errOut)) {
            return false;
        }
    }

    SlotStatus cur = QuerySlotStatus(disks);
    if (!cur.valid || (cur.activeSlot != 'a' && cur.activeSlot != 'b')) {
        errOut = "Could not unambiguously determine current active boot slot";
        return false;
    }

    if (cur.activeSlot == targetSlot) {
        auditLog.push_back(std::string("Already on slot ") + targetSlot + "; ensuring Successful=1, Retry=7");
        return MarkSlotSuccessful(disks, targetSlot, errOut);
    }

    // Track cross-disk pairs (e.g., Disk1 xbl_a <-> Disk2 xbl_b)
    struct PartRef {
        size_t   diskIdx;
        uint32_t entryIdx;
    };
    std::map<std::string, PartRef> crossA;
    std::map<std::string, PartRef> crossB;

    // Step 1: Process same-disk paired partitions (LUN0 & LUN4)
    for (size_t di = 0; di < disks.size(); ++di) {
        auto &d = disks[di];
        std::map<std::string, uint32_t> idxA;
        std::map<std::string, uint32_t> idxB;

        for (uint32_t i = 0; i < d.primaryHdr.numPartitionEntries; ++i) {
            const GptEntry *e = GetEntryPtr(d.primaryEntries, d.primaryHdr.sizeOfPartitionEntry, i);
            if (!e || IsZeroGuid(e->typeGuid)) {
                continue;
            }
            std::string name = ReadEntryNameAscii(*e);
            if (name.size() > 2 && name.ends_with("_a")) {
                idxA[name.substr(0, name.size() - 2)] = i;
            } else if (name.size() > 2 && name.ends_with("_b")) {
                idxB[name.substr(0, name.size() - 2)] = i;
            }
        }

        bool diskModified = false;
        for (const auto &[base, ai] : idxA) {
            auto itB = idxB.find(base);
            if (itB == idxB.end()) {
                crossA[base] = { di, ai };
                continue;
            }
            uint32_t bi = itB->second;
            GptEntry *ea = GetEntryPtr(d.primaryEntries, d.primaryHdr.sizeOfPartitionEntry, ai);
            GptEntry *eb = GetEntryPtr(d.primaryEntries, d.primaryHdr.sizeOfPartitionEntry, bi);
            if (!ea || !eb) {
                errOut = "Internal GPT entry pointer error";
                return false;
            }

            // Pairwise Type GUID swap (matches Qualcomm gpt-utils.cpp)
            std::array<uint8_t, 16> tmpGuid{};
            std::memcpy(tmpGuid.data(), ea->typeGuid, 16);
            std::memcpy(ea->typeGuid, eb->typeGuid, 16);
            std::memcpy(eb->typeGuid, tmpGuid.data(), 16);

            if (base == "boot") {
                uint64_t highA = ea->attributes & ~kAttrBootByteMask;
                uint64_t highB = eb->attributes & ~kAttrBootByteMask;
                if (targetSlot == 'a') {
                    ea->attributes = highA | kAttrBootActiveGood;
                    eb->attributes = highB | kAttrBootInactiveGood;
                } else {
                    ea->attributes = highA | kAttrBootInactiveGood;
                    eb->attributes = highB | kAttrBootActiveGood;
                }
            } else {
                // Swap Active + Successful bits (0x0044 << 48), preserve bit 60 (0x1000) & others,
                // and enforce Active=1 on targetSlot / Active=0 on inactive slot.
                uint64_t swapA = ea->attributes & kAttrSwapPairMask;
                uint64_t swapB = eb->attributes & kAttrSwapPairMask;
                ea->attributes = (ea->attributes & ~kAttrSwapPairMask) | swapB;
                eb->attributes = (eb->attributes & ~kAttrSwapPairMask) | swapA;
                if (targetSlot == 'a') {
                    ea->attributes |= kAttrActiveBit;
                    eb->attributes &= ~kAttrActiveBit;
                } else {
                    eb->attributes |= kAttrActiveBit;
                    ea->attributes &= ~kAttrActiveBit;
                }
            }
            diskModified = true;
            auditLog.push_back("Disk" + std::to_string(d.diskNumber) + " swap " + base + "_a <-> " + base + "_b");
        }

        for (const auto &[base, bi] : idxB) {
            if (idxA.find(base) == idxA.end()) {
                crossB[base] = { di, bi };
            }
        }

        if (diskModified) {
            d.dirty = true;
        }
    }

    // Step 2: Process cross-disk Boot LUN pairs (LUN1 *_a <-> LUN2 *_b: xbl, xbl_config, etc.)
    for (const auto &[base, refA] : crossA) {
        auto itB = crossB.find(base);
        if (itB == crossB.end()) {
            continue;
        }
        const PartRef &refB = itB->second;
        auto &da = disks[refA.diskIdx];
        auto &db = disks[refB.diskIdx];
        GptEntry *ea = GetEntryPtr(da.primaryEntries, da.primaryHdr.sizeOfPartitionEntry, refA.entryIdx);
        GptEntry *eb = GetEntryPtr(db.primaryEntries, db.primaryHdr.sizeOfPartitionEntry, refB.entryIdx);
        if (!ea || !eb) {
            errOut = "Internal cross-disk GPT pointer error";
            return false;
        }

        // Cross-disk Boot LUNs share identical Type GUIDs; only flip Active bit (bit 50).
        if (targetSlot == 'a') {
            ea->attributes |= kAttrActiveBit;
            eb->attributes &= ~kAttrActiveBit;
        } else {
            eb->attributes |= kAttrActiveBit;
            ea->attributes &= ~kAttrActiveBit;
        }
        da.dirty = true;
        db.dirty = true;
        auditLog.push_back(
            "Cross-disk flip " + base + "_a (Disk" + std::to_string(da.diskNumber) +
            ") <-> " + base + "_b (Disk" + std::to_string(db.diskNumber) + ")"
        );
    }

    // Step 3: Recompute primary & backup CRC32s and re-validate every modified disk
    for (auto &d : disks) {
        if (d.dirty) {
            RefreshGptChecksumsAndMirrorBackup(d);
            if (!ValidateGptImage(d, errOut)) {
                return false;
            }
        }
    }
    return true;
}

} // namespace uke::slot
