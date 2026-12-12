"""小米平板 7（xiaomi-uke）Windows 11 ARM64 一键刷入与分区管理工具。

默认双击 flash.cmd 即可进入中文交互式安装向导（无需任何额外参数，也无需手动准备 Windows 备份路径）：
  - 全新安装（原厂 32 分区）：自动备份原厂 GPT 与 boot_b 到本目录 backups/ -> 手动输入 Windows 空间（21~79 GiB）-> 选择双系统/临时启动 -> 自动分区、校验并刷入启动。
  - 重刷镜像（已有 35 分区）：支持保留当前分区大小仅重刷 Windows，不清空安卓数据。
  - 恢复原厂分区表：双击 flash_restore_original.cmd，自动识别 backups/ 内的同机原厂备份恢复。
  - 临时启动 Windows：双击 boot_win_temp.cmd（在 Fastboot A 槽下临时引导 Mu-uke.img）。
"""
import argparse
import datetime
import hashlib
import json
import os
import re
import subprocess as sp
import sys
import time
import uuid
from pathlib import Path
from flash_device import Fastboot, Recovery, list_usb_serials, same
from flash_gpt import ESP, G, MSR, S, TYPES, GPT, need, related, split
from flash_inputs import ROOT, digest, package, tool
from transport import space

WIN_IMAGE = 16 * G
BACKUPS_DIR = ROOT / 'backups'


def banner():
    print('=' * 68, flush=True)
    print('  小米平板 7 (xiaomi-uke) Windows 11 ARM64 一键刷入工具', flush=True)
    print('=' * 68, flush=True)
    print('【重要提醒】', flush=True)
    print('  1. 首次全新分区会清空 Android userdata（所有应用与个人文件），', flush=True)
    print('     请务必先自行备份，或先运行 tools\\android_backup_restore\\backup_android.cmd。', flush=True)
    print('  2. 请确保平板已解锁 Bootloader，并已进入 A 槽 TWRP（Recovery）通过 USB 连接电脑。', flush=True)
    print('  3. 刷入前脚本会自动将本机原厂分区表与 boot_b 备份到本目录 backups\\，', flush=True)
    print('     无需手动输入任何备份路径；救援槽 boot_a 全程不会被修改。', flush=True)
    print('-' * 68, flush=True)


def verified_raw():
    p = package('Mu-uke.img')
    with p.open('rb') as f:
        need(f.read(8) == b'ANDROID!' and 4096 <= p.stat().st_size <= (96 << 20),
             'Mu-uke.img 格式或大小异常')
    return p


def avb_path():
    matches = [p for p in ROOT.glob('Mu-uke*.img') if 'avb' in p.name.lower()]
    need(len(matches) == 1, '发布目录缺少唯一的 Mu-uke*avb*.img 双系统引导镜像')
    return package(matches[0].name)


def pick_usb_device(serial, kind, exe, mode_name, batch):
    while True:
        found = list_usb_serials(kind, exe=exe)
        if serial is not None:
            if serial in found:
                return serial
            need(not batch, f'未在 {mode_name} 模式找到指定设备 {serial}（当前在线: {", ".join(found) or "无"}）')
            ans = input(f'未检测到设备 {serial}（{mode_name}），请检查 USB 连接后按回车重试（输入 q 退出）：').strip()
            if ans.lower() == 'q':
                raise SystemExit('已取消操作。')
            continue
        if len(found) == 1:
            print(f'已自动检测到 {mode_name} 设备：{found[0]}', flush=True)
            return found[0]
        if len(found) > 1:
            need(not batch, f'检测到多个 {mode_name} 设备，请使用 --serial 指定: {", ".join(found)}')
            print(f'检测到多台 {mode_name} 设备，请选择编号：', flush=True)
            for idx, s in enumerate(found, 1):
                print(f'  [{idx}] {s}', flush=True)
            sel = input('请输入编号（输入 q 退出）：').strip()
            if sel.lower() == 'q':
                raise SystemExit('已取消操作。')
            if sel.isdecimal() and 1 <= int(sel) <= len(found):
                return found[int(sel) - 1]
            print('输入无效，请重试。', flush=True)
            continue
        need(not batch, f'未检测到处于 {mode_name} 模式的 USB 设备')
        ans = input(f'未检测到 {mode_name} 设备，请将平板进入 {mode_name} 并插好 USB 线后按回车重试（输入 q 退出）：').strip()
        if ans.lower() == 'q':
            raise SystemExit('已取消操作。')


def prompt_size(userdata_bytes):
    max_gib = min(79, int((userdata_bytes - 16 * G) // G))
    need(max_gib >= 21, f'当前 userdata 仅 {userdata_bytes / G:.2f} GiB，不足以划分 Windows 分区')
    while True:
        val = input(f'请输入分配给 Windows 的总空间大小（含 ESP/MSR，单位 GiB，范围 21～{max_gib}，推荐 52）：').strip()
        if val.isdecimal() and 20 < int(val) <= max_gib:
            return int(val)
        print(f'请输入 21 到 {max_gib} 之间的整数。', flush=True)


def prompt_boot_mode():
    print('\n请选择启动模式：', flush=True)
    print('  [1] 双系统模式（推荐）：写入 UEFI 到 boot_b，保留 boot_a 安卓救援槽；', flush=True)
    print('      桌面自带「重启到 Android」快捷方式，安卓端可刷 android\\ksu-uke-boot-windows.zip', flush=True)
    print('  [2] 临时启动模式：不改 boot_b，每次重启默认进安卓；', flush=True)
    print('      下次进 Windows 时进入 Fastboot 双击 boot_win_temp.cmd 即可', flush=True)
    while True:
        sel = input('请输入 1 或 2（直接回车默认 1）：').strip()
        if sel in ('', '1', 'dual'):
            return 'dual'
        if sel in ('2', 'temp'):
            return 'temp'
        print('输入无效，请输入 1 或 2。', flush=True)


def auto_backup_device(d, g, boot, paths, backup_root, operation):
    d.quiet()
    same(d.gpt(), g)
    needed = len(g.primary) + len(g.backup) + boot.parts['boot_b'].size + boot.parts['vbmeta_b'].size + (2 << 20)
    free = space(backup_root, needed * 115 // 100)
    ts = datetime.datetime.now().strftime('%Y%m%d_%H%M%S')
    out = backup_root / f'{d.serial}_{g.layout()}_{ts}'
    out.mkdir(parents=True, exist_ok=False)
    print(f'\n正在自动备份当前设备分区表与 boot_b（电脑可用空间 {free / G:.2f} GiB）...', flush=True)
    items = []

    def save_bytes(name, data, **extra):
        p = out / name
        with p.open('xb') as f:
            f.write(data)
            f.flush()
            os.fsync(f.fileno())
        h = hashlib.sha256(data).hexdigest()
        need(digest(p) == h, f'备份校验失败: {name}')
        items.append(dict(file=name, bytes=len(data), sha256=h, **extra))

    def save_block(name, dev_path, expected_bytes):
        p = out / name
        count = 0
        h = hashlib.sha256()
        with p.open('xb') as f:
            for chunk in d.blocks('cat ' + dev_path):
                count += len(chunk)
                need(count <= expected_bytes, f'备份超出分区大小: {name}')
                f.write(chunk)
                h.update(chunk)
            f.flush()
            os.fsync(f.fileno())
        got = h.hexdigest()
        need(count == expected_bytes and digest(p) == got, f'备份回读校验失败: {name}')
        items.append(dict(file=name, bytes=count, sha256=got, partition=name.removesuffix('.img')))

    save_bytes('sda-primary.bin', g.primary, lba=0)
    save_bytes('sda-backup.bin', g.backup, lba=g.last + 1)
    save_block('boot_b.img', paths['boot_b'], boot.parts['boot_b'].size)
    save_block('vbmeta_b.img', paths['vbmeta_b'], boot.parts['vbmeta_b'].size)
    doc = dict(
        schema='uke-autobackup-v1',
        serial=d.serial,
        product='uke',
        layout=g.layout(),
        disk_guid=str(uuid.UUID(bytes_le=g.guid)),
        sector_bytes=S,
        total_lbas=g.total,
        first_usable=g.first,
        last_usable=g.last,
        operation=operation,
        files=items,
    )
    mp = out / 'manifest.json'
    with mp.open('x', encoding='utf-8') as f:
        json.dump(doc, f, indent=2, ensure_ascii=False)
        f.flush()
        os.fsync(f.fileno())
    print(f'自动备份完成并已校验 SHA-256：{out}', flush=True)
    return out


def verify_release_files(mode):
    print('\n正在校验本地刷机包 SHA-256（与 checksums.sha256 比对）...', flush=True)
    esp_p = package('esp.img')
    win_p = package('win.img')
    raw_p = verified_raw()
    avb_p = avb_path() if mode == 'dual' else None
    print('刷机包完整性校验通过。', flush=True)
    return esp_p, win_p, raw_p, avb_p


def find_factory_backups(serial, backup_root):
    found = []
    if backup_root.is_dir():
        for mf in sorted(backup_root.glob('*/manifest.json'), reverse=True):
            try:
                doc = json.loads(mf.read_text(encoding='utf-8-sig'))
                if doc.get('product') != 'uke' or doc.get('serial') != serial:
                    continue
                p_bin = mf.parent / 'sda-primary.bin'
                b_bin = mf.parent / 'sda-backup.bin'
                if not (p_bin.is_file() and b_bin.is_file()):
                    continue
                g = GPT(doc['total_lbas'], p_bin.read_bytes(), b_bin.read_bytes())
                if g.layout() == 'factory':
                    found.append((mf.parent, doc, g))
            except Exception:
                continue
    return found


def do_restore(a, batch):
    print('=' * 68, flush=True)
    print('  小米平板 7 (xiaomi-uke) 恢复原厂 32 分区表工具', flush=True)
    print('=' * 68, flush=True)
    print('注意：恢复原厂分区表将删除 Windows 分区并重置 Android userdata。', flush=True)
    serial = pick_usb_device(a.serial, {'recovery'}, 'adb', 'Recovery (TWRP)', batch)
    d = Recovery(serial, a.installed_recovery_sha256, auto_quiesce=(a.installed_recovery_sha256 is None))
    old = d.gpt()
    if old.layout() == 'factory':
        print('当前平板已经是原厂 32 分区表，无需恢复。', flush=True)
        return

    src_dir = a.factory_backup
    target = None
    if src_dir is None:
        candidates = find_factory_backups(d.serial, a.backup_root)
        if candidates and not batch:
            print(f'\n在 {a.backup_root} 中找到以下同机原厂 32 分区备份：', flush=True)
            for idx, (folder, doc, _) in enumerate(candidates, 1):
                print(f'  [{idx}] {folder.name}', flush=True)
            sel = input('请选择编号（直接回车默认 1，或输入自定义备份目录路径）：').strip().strip('"')
            if sel == '':
                src_dir = candidates[0][0]
            elif sel.isdecimal() and 1 <= int(sel) <= len(candidates):
                src_dir = candidates[int(sel) - 1][0]
            else:
                src_dir = Path(sel)
        else:
            need(not batch, '未找到原厂分区备份，请使用 --factory-backup 指定包含 sda-primary.bin / sda-backup.bin 的目录')
            src_dir = Path(input('请拖入或输入同机原厂 32 分区备份目录路径：').strip().strip('"'))

    src_dir = src_dir.resolve()
    p_bin = src_dir / 'sda-primary.bin'
    b_bin = src_dir / 'sda-backup.bin'
    need(p_bin.is_file() and b_bin.is_file(), f'备份目录缺少 sda-primary.bin 或 sda-backup.bin: {src_dir}')
    if (src_dir / 'manifest.json').is_file():
        doc = json.loads((src_dir / 'manifest.json').read_text(encoding='utf-8-sig'))
        if 'serial' in doc:
            need(doc['serial'] == d.serial, f'备份序列号 {doc["serial"]} 与当前设备 {d.serial} 不一致，拒绝写入！')
        for rec in doc.get('files', []):
            if rec.get('file') in ('sda-primary.bin', 'sda-backup.bin'):
                need(digest(src_dir / rec['file']) == rec['sha256'], f'备份文件 SHA-256 校验失败: {rec["file"]}')

    target = GPT(old.total, p_bin.read_bytes(), b_bin.read_bytes())
    need(target.layout() == 'factory', '所选备份不是原厂 32 分区表')
    related(old, target)

    print('\n【恢复计划确认】', flush=True)
    print(f'  设备序列号：{d.serial}', flush=True)
    print(f'  备份来源  ：{src_dir}', flush=True)
    print(f'  当前布局  ：35 分区（userdata {old.parts["userdata"].size / G:.2f} GiB + Windows）', flush=True)
    print(f'  目标布局  ：原厂 32 分区（userdata {target.parts["userdata"].size / G:.2f} GiB）', flush=True)
    if a.check_only:
        print('原厂分区表预检通过，未执行恢复。', flush=True)
        return
    if not a.yes:
        need(input('\n确认恢复原厂 32 分区表？请输入 YES 并回车继续：').strip() == 'YES', '已取消操作')

    d.check_write_channel()
    d.replace_gpt(old, target)
    print('原厂 32 分区表已写入并逐字节回读校验通过，正在重启进入 Fastboot 复验...', flush=True)
    fb = d.to_fastboot()
    need(int(fb.var('partition-size:userdata'), 16) == target.parts['userdata'].size,
         'Fastboot 回读 userdata 大小与原厂 GPT 不符')
    fb.finish('restore')
    boot_bak = src_dir / 'boot_b.img'
    if boot_bak.is_file() and not batch:
        ans = input('\n检测到备份中含有原厂 boot_b.img，是否一并刷回原厂 boot_b？[y/N]：').strip().lower()
        if ans == 'y':
            sp.run([*fb.cmd, 'flash', 'boot_b', str(boot_bak)], check=True, timeout=300)
            print('已恢复原厂 boot_b。', flush=True)
    print('\n恢复完成！平板已停留在 Fastboot（A 槽激活）。', flush=True)
    print('提示：如需回到安卓，请执行 fastboot erase metadata 与 fastboot erase userdata 后重启，或直接进入 TWRP 格式化 Data。', flush=True)


def do_temp_boot(a, batch):
    print('=' * 68, flush=True)
    print('  小米平板 7 (xiaomi-uke) 临时引导进入 Windows 11', flush=True)
    print('=' * 68, flush=True)
    raw_p = verified_raw()
    serial = pick_usb_device(a.serial, {'fastboot'}, 'fastboot', 'Fastboot', batch)
    fb = Fastboot(serial)
    fb.finish('temp', raw_p)
    print('\n已发送临时 UEFI 引导（Mu-uke.img），平板正在启动 Windows 11！', flush=True)
    print('提示：本次未修改 boot_b，重启后自动回到 Android。', flush=True)


def run(a):
    need(not (a.temp_only and a.restore_original), '临时启动与恢复原厂不能同时选择')
    need(not (a.check_only and a.temp_only), '仅预检不能与临时启动同时选择')
    tool('fastboot')
    batch = a.yes or not sys.stdin.isatty()
    if a.temp_only:
        do_temp_boot(a, batch)
        return
    if a.restore_original:
        do_restore(a, batch)
        return

    banner()
    serial = pick_usb_device(a.serial, {'recovery'}, 'adb', 'Recovery (TWRP)', batch)
    print('正在连接平板并安全卸载 Recovery 挂载的分区...', flush=True)
    d = Recovery(serial, a.installed_recovery_sha256, auto_quiesce=(a.installed_recovery_sha256 is None))
    old = d.gpt()
    boot, paths = d.bootmap()
    layout = old.layout()
    repartition = (layout == 'factory')

    if repartition:
        print(f'检测到原厂 32 分区布局（总磁盘 {old.total * S / G:.2f} GiB，当前 userdata {old.parts["userdata"].size / G:.2f} GiB）。', flush=True)
        win_gib = a.win_gib
        if win_gib is None:
            need(not batch, '非交互模式请通过 --win-gib 指定 Windows 空间（21~79）')
            win_gib = prompt_size(old.parts['userdata'].size)
        need(20 < win_gib < 80, 'Windows 总空间必须是 21 到 79 之间的整数（GiB）')
        print(f'4Kn GPT 预检  容量 {old.n} 项，主表 LBA {old.pp}，副表 LBA {old.bp}，'
              f'两端表项预留 {old.first-2}/{old.total-old.last-2} 块。', flush=True)
        target = split(old, win_gib, 0)
        print(f'扩表计划  保留前 31 项和 userdata 起点，主表 LBA {target.pp}，'
              f'副表 LBA {target.bp}，容量 {target.n} 项。', flush=True)
    else:
        print(f'\n检测到平板已存在 Windows 分区（35 分区布局）：', flush=True)
        print(f'  Android userdata：{old.parts["userdata"].size / G:.2f} GiB', flush=True)
        print(f'  Windows (win)   ：{old.parts["win"].size / G:.2f} GiB', flush=True)
        if not batch:
            print('  [1] 保留当前分区大小，仅重刷 Windows 系统镜像（不清空安卓 userdata 数据）', flush=True)
            print('  [2] 退出（如需调整分区大小，请先双击 flash_restore_original.cmd 恢复原厂分区表）', flush=True)
            sel = input('请输入 1 或 2：').strip()
            if sel != '1':
                print('已取消操作。', flush=True)
                return
        target = old

    mode = a.boot_mode
    if mode is None:
        need(not batch, '非交互模式请通过 --boot-mode 指定 dual 或 temp')
        mode = prompt_boot_mode()
    need(mode in ('dual', 'temp'), '启动模式仅支持 dual 或 temp')

    esp_p, win_p, raw_p, avb_p = verify_release_files(mode)
    need(target.parts['esp'].size >= ESP and target.parts['win'].size >= WIN_IMAGE, '目标分区容量小于镜像要求')
    if mode == 'dual':
        need(avb_p.stat().st_size == boot.parts['boot_b'].size,
             f'Mu-uke-avb.img 大小 ({avb_p.stat().st_size}) 与本机 boot_b ({boot.parts["boot_b"].size}) 不符')

    print('\n' + '=' * 68, flush=True)
    print('  刷入方案确认', flush=True)
    print('=' * 68, flush=True)
    print(f'  设备序列号：{d.serial} (xiaomi-uke)', flush=True)
    if repartition:
        print(f'  分区操作  ：原厂 32 分区 -> 35 分区（会清空 Android userdata！）', flush=True)
        print(f'  Android   ：{old.parts["userdata"].size / G:.2f} GiB -> {target.parts["userdata"].size / G:.2f} GiB', flush=True)
        print(f'  Windows   ：ESP 512 MiB + MSR 16 MiB + WIN {target.parts["win"].size / G:.2f} GiB（首启自动扩满）', flush=True)
    else:
        print(f'  分区操作  ：保留现有 35 分区表，仅重刷 ESP 与 WIN（保留 Android userdata）', flush=True)
    print(f'  启动模式  ：{"双系统模式（写 UEFI 到 boot_b，保留 boot_a 安卓）" if mode == "dual" else "临时启动模式（不改 boot_b，需用 boot_win_temp.cmd）"}', flush=True)
    print(f'  自动备份  ：{a.backup_root.resolve()}', flush=True)
    print('=' * 68, flush=True)

    if a.check_only:
        print('预检全部通过（--check-only 模式未写入任何数据）。', flush=True)
        return
    if not a.yes:
        need(input('\n确认无误且已备份重要数据？请输入 YES 并回车开始刷入：').strip() == 'YES', '用户已取消刷入')

    d.check_write_channel()
    bak_dir = auto_backup_device(d, old, boot, paths, a.backup_root, mode)

    if repartition:
        print('\n[1/4] 正在写入新的 35 分区 GPT 并逐字节回读校验...', flush=True)
        d.replace_gpt(old, target)
        print('新分区表写入并校验成功！', flush=True)
    else:
        print('\n[1/4] 分区表无需改动，跳过 GPT 写入。', flush=True)

    print('\n[2/4] 正在重启平板进入 Fastboot 并核对分区容量...', flush=True)
    fb = d.to_fastboot()
    for k in ('userdata', *TYPES):
        got_sz = int(fb.var('partition-size:' + k), 16)
        need(got_sz == target.parts[k].size, f'Fastboot 识别的 {k} 分区大小不匹配 ({got_sz} != {target.parts[k].size})')
    print('Fastboot 分区容量核对全部一致。', flush=True)

    if repartition:
        print('\n[3/4] 正在清空调整大小后的 Android userdata 与 metadata（重置 FBE 密钥）并刷入 ESP + Windows 11 镜像（约 6～8 分钟）...', flush=True)
        fb.run('erase', 'metadata')
        fb.run('erase', 'userdata')
    else:
        print('\n[3/4] 正在刷入 ESP + Windows 11 镜像（约 6～8 分钟）...', flush=True)

    sp.run([*fb.cmd, 'flash', 'esp', str(esp_p)], check=True, timeout=600)
    sp.run([*fb.cmd, '-S', '256M', 'flash', 'win', str(win_p)], check=True, timeout=2400)

    print('\n[4/4] 正在配置引导并启动 Windows 11...', flush=True)
    if mode == 'dual':
        sp.run([*fb.cmd, 'flash', 'boot_b', str(avb_p)], check=True, timeout=300)
        fb.finish('dual')
        print('\n' + '=' * 68, flush=True)
        print('  刷入完成！平板正在从 B 槽首次启动 Windows 11！', flush=True)
        print('=' * 68, flush=True)
        print('  • 首次启动约需 2～4 分钟（准备设备 -> 重启 -> 自动扩容 C 盘与配置驱动 -> 进入 OOBE）。', flush=True)
        print('  • OOBE 阶段支持跳过联网直接创建本地账号。', flush=True)
        print('  • Windows 切回 Android：双击公共桌面「重启到 Android (Reboot to Android)」或 UkePadHub。', flush=True)
        print('  • Android 切回 Windows：在 KernelSU 中刷入 android\\ksu-uke-boot-windows.zip 后点 Action。', flush=True)
        print(f'  • 本机原厂分区表与 boot_b 已自动备份至：{bak_dir}', flush=True)
        print('=' * 68, flush=True)
    else:
        fb.finish('temp', raw_p)
        print('\n' + '=' * 68, flush=True)
        print('  刷入完成！已临时引导进入 Windows 11！', flush=True)
        print('=' * 68, flush=True)
        print('  • 本次未修改 boot_b，重启后默认回到 Android。', flush=True)
        print('  • 下次启动 Windows：平板进 Fastboot 后双击 boot_win_temp.cmd 即可。', flush=True)
        print(f'  • 本机原厂分区表与 boot_b 已自动备份至：{bak_dir}', flush=True)
        print('=' * 68, flush=True)


def parser():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('--serial', help='指定平板 USB 序列号（多台设备连接时可选）')
    p.add_argument('--win-gib', type=int, help='分配给 Windows 的总空间 GiB（21~79，含 ESP/MSR）')
    p.add_argument('--boot-mode', choices=('dual', 'temp'), help='启动模式：dual（双系统）或 temp（临时启动）')
    p.add_argument('--backup-root', type=Path, default=BACKUPS_DIR, help='自动备份保存目录（默认本目录 backups\\）')
    p.add_argument('--restore-original', action='store_true', help='恢复原厂 32 分区表')
    p.add_argument('--factory-backup', type=Path, help='指定用于恢复的原厂 32 分区备份目录')
    p.add_argument('--installed-recovery-sha256', help='可选：强制校验已刷入 recovery_a 的完整 SHA-256')
    p.add_argument('--temp-only', action='store_true', help='仅在 Fastboot 下临时引导 Mu-uke.img')
    p.add_argument('--check-only', action='store_true', help='仅做环境与分区预检，不写入任何数据')
    p.add_argument('--yes', action='store_true', help='跳过最终 YES 确认（仅用于自动脚本）')
    return p


if __name__ == '__main__':
    try:
        run(parser().parse_args())
    except KeyboardInterrupt:
        sys.exit('操作已被用户中断。')
    except Exception as e:
        sys.exit('错误：' + str(e))
