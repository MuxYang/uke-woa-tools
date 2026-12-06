// SPDX-License-Identifier: MIT
// Offline host unit tests for Qualcomm UFS A/B GPT slot-switching engine.
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "../src/slot_switch_core.h"

using namespace uke::slot;

static void SetName(GptEntry &e, const char *ascii) {
    std::memset(e.name, 0, sizeof(e.name));
    for (size_t i = 0; ascii[i] != '\0' && i < 36; ++i) {
        e.name[i] = static_cast<uint16_t>(static_cast<uint8_t>(ascii[i]));
    }
}

static void SetGuid(uint8_t dst[16], uint8_t tag) {
    for (int i = 0; i < 16; ++i) {
        dst[i] = static_cast<uint8_t>(tag ^ static_cast<uint8_t>(i * 17 + 3));
    }
}

static DiskGptImage MakeDisk(int num, uint32_t entriesCount, const std::vector<GptEntry> &parts) {
    DiskGptImage img{};
    img.diskNumber = num;
    img.sectorSize = 4096;
    img.primaryHdrSector.assign(4096, 0);
    img.backupHdrSector.assign(4096, 0);
    size_t arrBytes = static_cast<size_t>(entriesCount) * sizeof(GptEntry);
    size_t aligned = ((arrBytes + 4095) / 4096) * 4096;
    img.primaryEntries.assign(aligned, 0);
    img.backupEntries.assign(aligned, 0);

    for (size_t i = 0; i < parts.size(); ++i) {
        std::memcpy(img.primaryEntries.data() + i * sizeof(GptEntry), &parts[i], sizeof(GptEntry));
    }

    GptHeader pHdr{};
    pHdr.signature = kGptSignature;
    pHdr.revision = 0x00010000U;
    pHdr.headerSize = 92;
    pHdr.myLba = 1;
    pHdr.alternateLba = 1000;
    pHdr.firstUsableLba = 6;
    pHdr.lastUsableLba = 994;
    SetGuid(pHdr.diskGuid, static_cast<uint8_t>(0xD0 + num));
    pHdr.partitionEntryLba = 2;
    pHdr.numPartitionEntries = entriesCount;
    pHdr.sizeOfPartitionEntry = sizeof(GptEntry);

    GptHeader bHdr = pHdr;
    bHdr.myLba = 1000;
    bHdr.alternateLba = 1;
    bHdr.partitionEntryLba = 995;

    std::memcpy(img.primaryHdrSector.data(), &pHdr, sizeof(pHdr));
    std::memcpy(img.backupHdrSector.data(), &bHdr, sizeof(bHdr));
    RefreshGptChecksumsAndMirrorBackup(img);
    return img;
}

int main() {
    // 1. Standard IEEE 802.3 CRC32 vector ("123456789" -> 0xCBF43926)
    const uint8_t vec[] = { '1','2','3','4','5','6','7','8','9' };
    assert(ComputeCrc32(vec, sizeof(vec)) == 0xCBF43926U);

    // 2. Build realistic Pad 7 LUN0/1/2/4 synthetic disks
    GptEntry vmA{}, vmB{};
    SetGuid(vmA.typeGuid, 0x11); SetName(vmA, "vbmeta_system_a"); vmA.attributes = 0x1004ULL << 48;
    SetGuid(vmB.typeGuid, 0x12); SetName(vmB, "vbmeta_system_b"); vmB.attributes = 0x1000ULL << 48;
    auto disk0 = MakeDisk(0, 36, { vmA, vmB });

    GptEntry xblA{};
    SetGuid(xblA.typeGuid, 0x20); SetName(xblA, "xbl_a"); xblA.attributes = 0x10C4ULL << 48;
    auto disk1 = MakeDisk(1, 8, { xblA });

    GptEntry xblB{};
    SetGuid(xblB.typeGuid, 0x20); SetName(xblB, "xbl_b"); xblB.attributes = 0x10C0ULL << 48;
    auto disk2 = MakeDisk(2, 8, { xblB });

    GptEntry uefiA{}, uefiB{}, ablA{}, ablB{}, bootA{}, bootB{}, initA{}, initB{};
    SetGuid(uefiA.typeGuid, 0x31); SetName(uefiA, "uefi_a");      uefiA.attributes = 0x1044ULL << 48;
    SetGuid(uefiB.typeGuid, 0x32); SetName(uefiB, "uefi_b");      uefiB.attributes = 0x1000ULL << 48;
    SetGuid(ablA.typeGuid,  0x41); SetName(ablA,  "abl_a");       ablA.attributes  = 0x1044ULL << 48;
    SetGuid(ablB.typeGuid,  0x77); SetName(ablB,  "abl_b");       ablB.attributes  = 0x1000ULL << 48;
    SetGuid(bootA.typeGuid, 0x51); SetName(bootA, "boot_a");      bootA.attributes = 0x0077ULL << 48;
    SetGuid(bootB.typeGuid, 0x77); SetName(bootB, "boot_b");      bootB.attributes = 0x003AULL << 48;
    SetGuid(initA.typeGuid, 0x61); SetName(initA, "init_boot_a"); initA.attributes = 0x0044ULL << 48;
    SetGuid(initB.typeGuid, 0x61); SetName(initB, "init_boot_b"); initB.attributes = 0x0000ULL << 48;
    auto disk4 = MakeDisk(4, 68, { uefiA, uefiB, ablA, ablB, bootA, bootB, initA, initB });

    std::vector<DiskGptImage> disks = { disk0, disk1, disk2, disk4 };
    std::string err;
    for (const auto &d : disks) {
        assert(ValidateGptImage(d, err));
    }

    auto st0 = QuerySlotStatus(disks);
    assert(st0.valid && st0.activeSlot == 'a' && st0.bootDisk == 4);

    // 3. Switch A -> B
    std::vector<std::string> log;
    assert(ApplyQualcommSlotSwitch(disks, 'b', log, err));
    auto stB = QuerySlotStatus(disks);
    assert(stB.valid && stB.activeSlot == 'b');
    assert(stB.bootBAttr == kAttrBootActiveGood);
    assert(stB.bootAAttr == kAttrBootInactiveGood);

    // Verify Type GUIDs swapped pairwise on Disk0 & Disk4, and Active bit flipped on Disk1/Disk2
    const auto *d0VmA = GetEntryPtr(disks[0].primaryEntries, 128, 0);
    const auto *d0VmB = GetEntryPtr(disks[0].primaryEntries, 128, 1);
    assert(std::memcmp(d0VmB->typeGuid, vmA.typeGuid, 16) == 0);
    assert(std::memcmp(d0VmA->typeGuid, vmB.typeGuid, 16) == 0);
    assert(d0VmB->attributes == (0x1004ULL << 48));
    assert(d0VmA->attributes == (0x1000ULL << 48));

    const auto *d1Xbl = GetEntryPtr(disks[1].primaryEntries, 128, 0);
    const auto *d2Xbl = GetEntryPtr(disks[2].primaryEntries, 128, 0);
    assert(d1Xbl->attributes == (0x10C0ULL << 48));
    assert(d2Xbl->attributes == (0x10C4ULL << 48));

    const auto *d4BootA = GetEntryPtr(disks[3].primaryEntries, 128, 4);
    const auto *d4BootB = GetEntryPtr(disks[3].primaryEntries, 128, 5);
    assert(std::memcmp(d4BootB->typeGuid, bootA.typeGuid, 16) == 0);
    assert(std::memcmp(d4BootA->typeGuid, bootB.typeGuid, 16) == 0);

    // 4. Switch B -> A roundtrip restores all Type GUIDs & non-boot attributes bit-for-bit
    log.clear();
    assert(ApplyQualcommSlotSwitch(disks, 'a', log, err));
    auto stA2 = QuerySlotStatus(disks);
    assert(stA2.valid && stA2.activeSlot == 'a');
    assert(stA2.bootAAttr == kAttrBootActiveGood);
    assert(stA2.bootBAttr == kAttrBootInactiveGood);
    assert(std::memcmp(GetEntryPtr(disks[3].primaryEntries, 128, 4)->typeGuid, bootA.typeGuid, 16) == 0);
    assert(std::memcmp(GetEntryPtr(disks[3].primaryEntries, 128, 5)->typeGuid, bootB.typeGuid, 16) == 0);
    assert(GetEntryPtr(disks[1].primaryEntries, 128, 0)->attributes == (0x10C4ULL << 48));
    assert(GetEntryPtr(disks[2].primaryEntries, 128, 0)->attributes == (0x10C0ULL << 48));

    // 5. MarkSlotSuccessful sets bit 54 + Retry=7 and clears Unbootable without swapping GUIDs
    GetEntryPtr(disks[3].primaryEntries, 128, 4)->attributes = 0x0017ULL << 48; // Retry=2, Success=0
    RefreshGptChecksumsAndMirrorBackup(disks[3]);
    assert(MarkSlotSuccessful(disks, 'a', err));
    assert((GetEntryPtr(disks[3].primaryEntries, 128, 4)->attributes & kAttrSuccessBit) != 0);
    assert((GetEntryPtr(disks[3].primaryEntries, 128, 4)->attributes & kAttrRetryMask) == kAttrRetryMask);

    // 6. Fail-closed on corrupted CRC32
    disks[3].primaryHdrSector[20] ^= 0xFF;
    assert(!ValidateGptImage(disks[3], err));
    assert(!ApplyQualcommSlotSwitch(disks, 'b', log, err));

    std::printf("UKE_SLOT_SWITCH_TEST=PASS (CRC32, A->B->A roundtrip, GUID swap, mark-successful, corrupt fail-closed)\n");
    return 0;
}
