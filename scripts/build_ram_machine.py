#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Build a private, disposable QEMU with a synthetic CPH2205 RAM fixture."""
import argparse
import hashlib
from pathlib import Path
import shutil
import subprocess
import tarfile

FILES = ('oppo-ram.inc', 'ram-devices.h', 'rails.h', 'sd-reader.h')
TEMPLATE = Path(__file__).resolve().parent / 'qemu-hardware/native-ram'
PIN = '6a0888e806c2ffc0c5f0733e974f9aea55491950d3c47c98669c8b236dde59ae'
VIRT = '25ba8b095c0999cc1e2e9b89e9e75e990c8aa74da2a54c48914f30befdc0e67c'
DEFAULT = '16c4a9e12081911634685f48eb23a65844c3398e55968ed6d4ec9bd1cb030461'
OPTIONS = ['--target-list=aarch64-softmmu', '--without-default-features',
           '--without-default-devices', '--disable-download', '--disable-docs',
           '--disable-install-blobs', '--disable-tools', '--disable-guest-agent',
           '--disable-debug-info', '--disable-werror', '--enable-tcg',
           '--enable-plugins', '--enable-fdt=system']


def sha(path):
    with path.open('rb') as f:
        return hashlib.file_digest(f, 'sha256').hexdigest()


def verified(path, digest):
    if path.is_symlink() or not path.is_file() or sha(path) != digest:
        raise ValueError(f'Unexpected build input: {path.name}')


def changes(text):
    # One Aff1 group per CPU. The in-tree QEMU GICv3 and PSCI models
    # generate the redistributor affinities and CPU power states themselves.
    # Move unrelated platform and PCI windows away from board register space.
    for key, replacement in (
            ('{ 0x08000000, 0x00010000 }', '{ 0x0c000000, 0x00040000 }'),
            ('{ 0x080A0000, 0x00F60000 }', '{ 0x0c040000, 0x00200000 }'),
            ('{ 0x0c000000, 0x02000000 }', '{ 0x0b000000, 0x01000000 }'),
            ('{ 0x10000000, 0x2eff0000 }', '{ 0x20000000, 0x1eff0000 }'),
            ('clustersz = GICV3_TARGETLIST_BITS;', 'clustersz = 1;'),
            ('static void machvirt_init(MachineState *machine)',
             '#include "oppo-ram.inc"\n\nstatic void machvirt_init(MachineState *machine)'),
            ('    create_gic(vms, sysmem);', '    create_gic(vms, sysmem);\n    oppo_ram_init(machine, sysmem);')):
        if text.count(key) != 1:
            raise ValueError('Unrecognized QEMU board version')
        text = text.replace(key, replacement)
    return text


def intid_variant(text):
    """Mirror only the standard INTID count seen on the board in lab 28."""
    key = '#define NUM_IRQS 256\n'
    if text.count(key) != 1 or text.count('qdev_prop_set_uint32(vms->gic, "num-irq", NUM_IRQS + 32);') != 1:
        raise ValueError('Unknown virt GIC configuration')
    # QEMU adds the 32 private IDs. Keep its distributor, interrupt wiring
    # and redistributors, including the base of the per-CPU inputs.
    return text.replace(key, '#define NUM_IRQS 480\n')


def skip_blobs(source):
    # Debian's +ds tarball omits packaged firmware images. Meson still
    # tries to extract them if bzip2 is installed even with install_blobs off.
    rules = source / 'pc-bios/meson.build'
    verified(rules, '45378c725d02525d02bb9cc2ca81ba235e6654c91cd66f02e015188106209de2')
    rules.write_text('unpack_edk2_blobs = false\n' + rules.read_text())


def stage(source, model=TEMPLATE, *, phone_intids=False, spm=False, stream=False, rate=False,
          pace=False, burst=False, dma=False, winpe=False, opaque=False, windows=False):
    board = source / 'hw/arm/virt.c'
    devices = source / 'configs/devices/aarch64-softmmu/default.mak'
    verified(board, VIRT)
    verified(devices, DEFAULT)
    skip_blobs(source)
    source_text = changes(board.read_text())
    board.write_text(intid_variant(source_text) if phone_intids else source_text)
    devices.write_text('CONFIG_ARM_VIRT=y\nCONFIG_GENERIC_LOADER=y\n')
    for name in (('oppo-spm.inc',) if spm else FILES):
        src = model / name
        dst = board.with_name('oppo-ram.inc' if spm else name)
        if src.is_symlink() or not src.is_file() or dst.is_symlink() or dst.exists():
            raise ValueError(f'Unexpected model path: {name}')
        shutil.copyfile(src, dst)
    if windows:
        opaque = True
    if opaque:
        winpe = True
    if winpe:
        dma = True
    if dma:
        burst = True
    if burst:
        pace = True
    if stream or rate or pace:
        stage_stream(board.parent, model)
    if rate or pace:
        stage_rate(board.parent, model)
    if pace:
        stage_pace(board.parent, model)
    if burst:
        stage_burst(board.parent, model)
    if dma:
        stage_dma(board.parent, model)
    if winpe:
        stage_winpe(board.parent, model)
    if opaque:
        stage_opaque(board.parent, model)
    if windows:
        stage_windows(board.parent, model)


def stage_stream(out, model=TEMPLATE):
    """Keep the historical, hash-pinned RAM replay unchanged."""
    inc = out / 'oppo-ram.inc'
    reader = out / 'sd-reader.h'
    patch = model / 'sd-stream.patch'
    verified(inc, 'fdf2ddb3add1f50d2640ee2398eba128ee321fc43e3126942a70498fe7db1dde')
    verified(reader, 'a11d76ae718587c25c7e7f13ee412881e4298ac7a394449af9263a19ce7fcda8')
    verified(patch, 'e223dc4a71109b5900636f6a8725201219f658cecd08075e4bf3942ea2580770')
    subprocess.run(['patch', '-p1', '--batch', '--forward', '--fuzz=0'],
                   input=patch.read_bytes(), cwd=out, check=True, stdout=subprocess.PIPE)
    inc.write_bytes(b'#define SD_STREAM_FIXTURE 1\n' + inc.read_bytes())
    verified(inc, 'ac9d38d1df2d2f18f626ddaf07511f5ff467297ce732ef1bd36e07af3b711b08')
    verified(reader, '1696d69b833a2006d6672de19d87b1c4192c6706af929f45172e8079c228f9f4')


def stage_rate(out, model=TEMPLATE):
    """Add a strict default-speed clock model only on top of STREAM."""
    inc, top, sd = (out / name for name in ('oppo-ram.inc', 'ram-devices.h', 'sd-reader.h'))
    patch = model / 'sd-rate.patch'
    verified(inc, 'ac9d38d1df2d2f18f626ddaf07511f5ff467297ce732ef1bd36e07af3b711b08')
    verified(top, 'c2d2477d59a524b99f27a7ffa36a37978e898ae80de0fe67fcbb9bab70e170bb')
    verified(sd, '1696d69b833a2006d6672de19d87b1c4192c6706af929f45172e8079c228f9f4')
    verified(patch, 'a4b8dbed66e41c55dee3ec6328e581bc34261b82b97e94af20dfd8cbe679c3db')
    subprocess.run(['patch', '-p1', '--batch', '--forward', '--fuzz=0'],
                   input=patch.read_bytes(), cwd=out, check=True, stdout=subprocess.PIPE)
    verified(inc, 'f8d460469a431beeba8f1fd1d394336df8ed98bf36cb683cf0393ec5ab08f8ba')
    verified(top, '8fbc443dec5a51416304e108e99204a8647d606b77ba73a39d3754bb57f5078c')
    verified(sd, '281adda83c6161d56392c24a4a9fbb8b5346792407f4fe5119c7786696e1a449')


def stage_pace(out, model=TEMPLATE):
    """Check PACE exclusively against the pinned RATE fixture."""
    inc, top, sd = (out / name for name in ('oppo-ram.inc', 'ram-devices.h', 'sd-reader.h'))
    patch = model / 'sd-pace.patch'
    verified(inc, 'f8d460469a431beeba8f1fd1d394336df8ed98bf36cb683cf0393ec5ab08f8ba')
    verified(top, '8fbc443dec5a51416304e108e99204a8647d606b77ba73a39d3754bb57f5078c')
    verified(sd, '281adda83c6161d56392c24a4a9fbb8b5346792407f4fe5119c7786696e1a449')
    verified(patch, 'f28e7d3d45d59a58c65f40d8fb64907a0d0c07ca542f7687812c4c285d1e1674')
    subprocess.run(['patch', '-p1', '--batch', '--forward', '--fuzz=0'],
                   input=patch.read_bytes(), cwd=out, check=True, stdout=subprocess.PIPE)
    verified(inc, 'c532c163189b5446adb606bdd0fd8088d78d33607f178350f80c7c56489f30ae')
    verified(top, '8b5d4d49c4c4df3a9ec9e1c1602f8ae6d284cd259b54796cf57cabe5dfc054d9')
    verified(sd, 'eed8aed49e921bec533dfe7e993a312ab733dd8e2875722beffde1cca39a5144')


def stage_burst(out, model=TEMPLATE):
    """Enable 512 KiB commands only after the High Speed control reads."""
    inc, top, sd = (out / name for name in ('oppo-ram.inc', 'ram-devices.h', 'sd-reader.h'))
    patch = model / 'sd-burst.patch'
    verified(inc, 'c532c163189b5446adb606bdd0fd8088d78d33607f178350f80c7c56489f30ae')
    verified(top, '8b5d4d49c4c4df3a9ec9e1c1602f8ae6d284cd259b54796cf57cabe5dfc054d9')
    verified(sd, 'eed8aed49e921bec533dfe7e993a312ab733dd8e2875722beffde1cca39a5144')
    verified(patch, '9ac1bc812e0b429b954813c33fae1556ce012220419e780366e18a8b2d640c3e')
    subprocess.run(['patch', '-p1', '--batch', '--forward', '--fuzz=0'],
                   input=patch.read_bytes(), cwd=out, check=True, stdout=subprocess.PIPE)
    verified(inc, '6bdb002b2150a32b2b8dc06a684cb0a9ccaa27d202bf8db2924de1c97832114a')
    verified(top, '8b5d4d49c4c4df3a9ec9e1c1602f8ae6d284cd259b54796cf57cabe5dfc054d9')
    verified(sd, 'a5c2779f2681ada50a141b75af7e44d72536a0ac43f58d114e53a948662b7226')


def stage_dma(out, model=TEMPLATE):
    """Add bounded receive transfers and error injection to the BURST fixture."""
    inc, sd = (out / name for name in ('oppo-ram.inc', 'sd-reader.h'))
    patch = model / 'sd-dma.patch'
    verified(inc, '6bdb002b2150a32b2b8dc06a684cb0a9ccaa27d202bf8db2924de1c97832114a')
    verified(sd, 'a5c2779f2681ada50a141b75af7e44d72536a0ac43f58d114e53a948662b7226')
    verified(patch, '1df8e91dc37d99856aaea6ed46c9034e1a9e2e016b8b647d5974b08dcbdf8b61')
    subprocess.run(['patch', '-p1', '--batch', '--forward', '--fuzz=0'],
                   input=patch.read_bytes(), cwd=out, check=True, stdout=subprocess.PIPE)
    verified(inc, 'e2c77d50682f18bd7d85883e3a071199f86ba27c6c0a53a7d9c736bdda9ac6cd')
    verified(sd, '3dccb2fdecb83a1ddaa31248e16ee27c343ae9138a3c48c11479d423c93145cf')


def stage_winpe(out, model=TEMPLATE):
    """Keep BURST's pilot checks, with no timed controls before the WinPE loader."""
    inc, sd = (out / name for name in ('oppo-ram.inc', 'sd-reader.h'))
    patch = model / 'sd-winpe.patch'
    verified(inc, 'e2c77d50682f18bd7d85883e3a071199f86ba27c6c0a53a7d9c736bdda9ac6cd')
    verified(sd, '3dccb2fdecb83a1ddaa31248e16ee27c343ae9138a3c48c11479d423c93145cf')
    verified(patch, 'de58c480f7f8946479845dbbaf02bfeb56be84a1c286083418a90ec853a3aae3')
    subprocess.run(['patch', '-p1', '--batch', '--forward', '--fuzz=0'],
                   input=patch.read_bytes(), cwd=out, check=True, stdout=subprocess.PIPE)
    verified(inc, '42fdd4964523856fe1619c80a3960822ceded6bbc1bf35962bafd45b6adc22f8')
    verified(sd, '7c634fd545310da9939578de1f7ec813df119f10c7973b2980ea147b2e55f816')


def stage_opaque(out, model=TEMPLATE):
    """Check the existing WinPE fixture, then model the single GOP blend write."""
    inc, top = (out / name for name in ('oppo-ram.inc', 'ram-devices.h'))
    patch = model / 'sd-opaque.patch'
    verified(inc, '42fdd4964523856fe1619c80a3960822ceded6bbc1bf35962bafd45b6adc22f8')
    verified(top, '8b5d4d49c4c4df3a9ec9e1c1602f8ae6d284cd259b54796cf57cabe5dfc054d9')
    verified(patch, 'd0b7b90e11126e70441ce6cb63add730c23ab5d8d51c797e9a2413ac77919630')
    subprocess.run(['patch', '-p1', '--batch', '--forward', '--fuzz=0'],
                   input=patch.read_bytes(), cwd=out, check=True, stdout=subprocess.PIPE)
    verified(inc, 'da8f879821b89519554ff8bee7ccd44b099a4b384c5df45e9f814afe51e06dd8')
    verified(top, '14af1c2538f008806b0c1b3a8dc6b0a07acc44256f5af2835c0bafae1053a3c4')


def stage_windows(out, model=TEMPLATE):
    """Map a full CPH2205-sized synthetic SD without preloading it into RAM."""
    inc, sd = (out / name for name in ('oppo-ram.inc', 'sd-reader.h'))
    patch = model / 'sd-windows.patch'
    verified(inc, 'da8f879821b89519554ff8bee7ccd44b099a4b384c5df45e9f814afe51e06dd8')
    verified(sd, '7c634fd545310da9939578de1f7ec813df119f10c7973b2980ea147b2e55f816')
    verified(patch, 'b3088d6e14f2fdb884b83c3a178dbf10c61c9079aa4a192a78790e33e7ddc465')
    subprocess.run(['patch', '-p1', '--batch', '--forward', '--fuzz=0'],
                   input=patch.read_bytes(), cwd=out, check=True, stdout=subprocess.PIPE)
    verified(inc, 'daea5fde6e72f63d2a4c982719b49ff7192cabe8f70d883e3c87f31259a4521b')
    verified(sd, '0e35af88147a3b44982701691ff74093a572b10e612b798cf52b04e90aa6690f')


def stage_windows_delay(out, model=TEMPLATE):
    """Exercise the Windows reader with delayed FIFO availability, on the PC only."""
    inc, sd = (out / name for name in ('oppo-ram.inc', 'sd-reader.h'))
    patch = model / 'sd-windows-delay.patch'
    verified(inc, 'daea5fde6e72f63d2a4c982719b49ff7192cabe8f70d883e3c87f31259a4521b')
    verified(sd, '0e35af88147a3b44982701691ff74093a572b10e612b798cf52b04e90aa6690f')
    verified(patch, 'f9535839581f7d3766e4baec76f17e20db8afbc5400f501077f32e838f6e5586')
    subprocess.run(['patch', '-p1', '--batch', '--forward', '--fuzz=0'],
                   input=patch.read_bytes(), cwd=out, check=True, stdout=subprocess.PIPE)
    verified(inc, '54d265107d0204bb40e5f270ab7691428c6ee8da2415baaa78eb2ac123923eeb')
    verified(sd, '86d74fdc31bd8de84bef6140341f7e85076756cb2436c0de796843a776fcbbfd')


def stage_touch(out, model=TEMPLATE, *, delayed=False):
    """Add only the synthetic FT3518/I2C0 path to a reviewed Windows model."""
    inc, top = (out / name for name in ('oppo-ram.inc', 'ram-devices.h'))
    patch = model / 'sd-touch.patch'
    header = model / 'touch-controller.h'
    verified(inc, '54d265107d0204bb40e5f270ab7691428c6ee8da2415baaa78eb2ac123923eeb' if delayed else
             'daea5fde6e72f63d2a4c982719b49ff7192cabe8f70d883e3c87f31259a4521b')
    verified(top, '14af1c2538f008806b0c1b3a8dc6b0a07acc44256f5af2835c0bafae1053a3c4')
    verified(patch, '3ab3822e5655521cb9e8a71fa5d4e275267a6fcbc0355d0263e3702cc24bd9b4')
    verified(header, 'd754c5b8d442e53db0c42e68be91b525d5a5d7b5d4df29637587db363647c8bf')
    with (out / header.name).open('xb') as f:
        f.write(header.read_bytes())
    verified(out / header.name, sha(header))
    subprocess.run(['patch', '-p1', '--batch', '--forward', '--fuzz=0'],
                   input=patch.read_bytes(), cwd=out, check=True, stdout=subprocess.PIPE)
    verified(inc, 'ec4ac26adb1a79ccf4c3c6bede1b4c50572473007d5208bb83c0aafc0aa58525' if delayed else
             'cdd70a1c916eb33c6cf07386d6bada01bea1871398fd9b7a6a355a79120ede6b')
    verified(top, '772bdf68ff163b8c8fe43f1f3d9aea5176ef04ad67e826d75dc516a28ef1f189')


def build(archive, out, jobs, *, phone_intids=False, spm=False, stream=False, rate=False,
          pace=False, burst=False, dma=False, winpe=False, opaque=False, windows=False,
          windows_delay=False, windows_touch=False, windows_touch_delay=False):
    sd = (stream, rate, pace, burst, dma, winpe, opaque, windows, windows_delay, windows_touch, windows_touch_delay)
    if sum(sd) > 1 or (any(sd) and (spm or phone_intids)):
        raise ValueError('Use a separate MSDC1 fixture')
    if phone_intids and spm:
        raise ValueError('The status fixture has no INTID variant')
    if not 1 <= jobs <= 32:
        raise ValueError('Use between 1 and 32 build jobs')
    verified(archive, PIN)
    # The digest is of the Debian source archive before any local modifications.
    out.mkdir()
    with tarfile.open(archive, 'r:xz') as tar:
        tar.extractall(out, filter='data')
    source = out / 'qemu-10.0.13'
    target = out / 'build'
    target.mkdir()
    stage(source, phone_intids=phone_intids, spm=spm, stream=stream, rate=rate, pace=pace, burst=burst, dma=dma,
          winpe=winpe, opaque=opaque, windows=windows or windows_delay or windows_touch or windows_touch_delay)
    if windows_delay or windows_touch_delay:
        stage_windows_delay(source / 'hw/arm')
    if windows_touch or windows_touch_delay:
        stage_touch(source / 'hw/arm', delayed=windows_touch_delay)
    subprocess.run([source / 'configure', *OPTIONS], cwd=target, check=True)
    subprocess.run(['ninja', '-j', str(jobs), 'qemu-system-aarch64'], cwd=target, check=True)
    program = target / 'qemu-system-aarch64'
    print(sha(program), program)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('archive', type=Path, help='Debian qemu_10.0.13+ds.orig.tar.xz')
    parser.add_argument('out', type=Path, help='New build directory on the tool volume')
    parser.add_argument('-j', type=int, default=6)
    variants = parser.add_mutually_exclusive_group()
    variants.add_argument('--phone-intids', action='store_true',
                        help='Model 512 standard GIC IDs instead of the original 288 for RAM comparisons')
    variants.add_argument('--spm', action='store_true', help='Use the isolated SEC status fixture without SD')
    variants.add_argument('--stream', action='store_true', help='Model read-only multiblock SD with a 384 MiB FAT image')
    variants.add_argument('--rate', action='store_true', help='Add the default-speed MSDC1 clock and query fixture')
    variants.add_argument('--winpe', action='store_true', help='Exercise the guarded ARM64 SD loader')
    variants.add_argument('--windows', action='store_true', help='Map the 60456960-sector Windows test SD')
    variants.add_argument('--windows-delay', action='store_true',
                          help='Stress the Windows SD reader with synthetic PIO delays')
    variants.add_argument('--windows-touch', action='store_true', help='Add the FT3518 to the Windows lab')
    variants.add_argument('--windows-touch-delay', action='store_true', help='FT3518 and delayed SD reads')
    variants.add_argument('--winpe-opaque', action='store_true', help='Model the guarded WinPE GOP handoff')
    variants.add_argument('--dma', action='store_true', help='Check guarded DMA reception on synthetic media')
    variants.add_argument('--burst', action='store_true', help='Exercise long High Speed reads and FIFO tails')
    variants.add_argument('--pace', action='store_true', help='Model the RATE inputs and volatile SD High Speed')
    args = parser.parse_args()
    build(args.archive.absolute(), args.out.absolute(), args.j, phone_intids=args.phone_intids,
          spm=args.spm, stream=args.stream, rate=args.rate, pace=args.pace, burst=args.burst, dma=args.dma,
          winpe=args.winpe, opaque=args.winpe_opaque, windows=args.windows,
          windows_delay=args.windows_delay, windows_touch=args.windows_touch,
          windows_touch_delay=args.windows_touch_delay)
