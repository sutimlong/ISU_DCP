#!/usr/bin/env python3
"""Generate small media fixtures with known pixel and sample values.

Used by the input-layer tests (ctest fixture "test_media"). Requires the
ffmpeg command-line tool. Everything is synthetic (lavfi sources), so the
expected values in tests/unit/test_input.cpp follow directly from the
parameters below.

Usage: python3 -I tools/make_test_media.py <output-dir>
"""
import os
import shutil
import subprocess
import sys


def ffmpeg(*args):
    exe = shutil.which("ffmpeg")
    if not exe:
        sys.exit("make_test_media: ffmpeg not found on PATH")
    subprocess.run([exe, "-nostdin", "-hide_banner", "-loglevel", "error", "-y", *args], check=True)


def write_png(path, w, h, rgb, bit_depth=8):
    """Exact RGB PNG (colour type 2). rgb = (r, g, b) code values for every pixel."""
    import struct, zlib
    sample = struct.pack(">HHH", *rgb) if bit_depth == 16 else bytes(rgb)
    raw = b"".join(b"\x00" + sample * w for _ in range(h))
    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))
    ihdr = struct.pack(">IIBBBBB", w, h, bit_depth, 2, 0, 0, 0)
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) + chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b""))


def write_png_grey8(path, w, h, value):
    """Exact 8-bit greyscale PNG (colour type 0), the same value in every pixel."""
    import struct, zlib
    raw = b"".join(b"\x00" + bytes([value]) * w for _ in range(h))
    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))
    ihdr = struct.pack(">IIBBBBB", w, h, 8, 0, 0, 0, 0)
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) + chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b""))


def write_tiff16(path, w, h, rgb):
    """Exact uncompressed little-endian 16-bit RGB TIFF."""
    import struct
    data = struct.pack("<HHH", *rgb) * (w * h)
    n = 10
    bps_off = 8 + 2 + n * 12 + 4
    data_off = bps_off + 6
    def short(tag, v):
        return struct.pack("<HHIHH", tag, 3, 1, v, 0)
    def long(tag, v):
        return struct.pack("<HHII", tag, 4, 1, v)
    entries = [short(256, w), short(257, h), struct.pack("<HHII", 258, 3, 3, bps_off), short(259, 1),
               short(262, 2), long(273, data_off), short(277, 3), short(278, h), long(279, len(data)),
               short(284, 1)]
    with open(path, "wb") as f:
        f.write(b"II" + struct.pack("<HI", 42, 8) + struct.pack("<H", n) + b"".join(entries) +
                struct.pack("<I", 0) + struct.pack("<HHH", 16, 16, 16) + data)


def write_y4m_422p10(path, w, h, frames, y, cb_even, cb_odd, cr):
    """10-bit 4:2:2 limited-range Y4M. Chroma columns alternate cb_even/cb_odd
    so chroma siting can be checked; Y and Cr are constant."""
    import struct
    cw = w // 2
    y_plane = struct.pack("<H", y) * (w * h)
    cb_plane = b"".join(struct.pack("<HH", cb_even, cb_odd) * (cw // 2) for _ in range(h))
    cr_plane = struct.pack("<H", cr) * (cw * h)
    with open(path, "wb") as f:
        f.write(f"YUV4MPEG2 W{w} H{h} F24:1 Ip A1:1 C422p10 XCOLORRANGE=LIMITED\n".encode())
        for _ in range(frames):
            f.write(b"FRAME\n" + y_plane + cb_plane + cr_plane)


def write_y4m_411p8(path, w, h, frames, y, cb, cr):
    """8-bit 4:1:1 YUV4MPEG2 (chroma a quarter as wide), the same colour in every pixel."""
    assert w % 4 == 0
    frame = bytes([y]) * (w * h) + bytes([cb]) * (w // 4 * h) + bytes([cr]) * (w // 4 * h)
    with open(path, "wb") as f:
        f.write(f"YUV4MPEG2 W{w} H{h} F24:1 Ip A1:1 C411\n".encode())
        for _ in range(frames):
            f.write(b"FRAME\n" + frame)


def main(out):
    os.makedirs(os.path.join(out, "png_seq"), exist_ok=True)
    os.makedirs(os.path.join(out, "tiff16_seq"), exist_ok=True)

    # 8-bit RGB PNG sequence, frames 1000..1002: red, mid grey (128), white.
    for i, rgb in enumerate([(255, 0, 0), (128, 128, 128), (255, 255, 255)]):
        write_png(os.path.join(out, "png_seq", f"f_{1000 + i:06d}.png"), 64, 36, rgb)

    # 16-bit RGB TIFF sequence: values a 8-bit path could not represent.
    for i in range(2):
        write_tiff16(os.path.join(out, "tiff16_seq", f"t_{i:04d}.tif"), 32, 16, (32896, 1, 65535))

    # 16-bit PNG, single frame.
    write_png(os.path.join(out, "png16.png"), 16, 8, (65535, 32768, 0), bit_depth=16)

    # 8-bit greyscale PNG: one component, so it takes the swscale fallback path.
    write_png_grey8(os.path.join(out, "grey8.png"), 16, 8, 128)

    # 8-bit 4:1:1 limited YUV (the DV layout), untagged, height < 720: the
    # swscale fallback has to apply the BT.601 matrix and the range.
    write_y4m_411p8(os.path.join(out, "yuv411p.y4m"), 16, 8, 2, 180, 100, 160)

    # 32-bit float EXR from the 16-bit PNG (decodes to planar float RGB).
    ffmpeg("-i", os.path.join(out, "png16.png"), "-pix_fmt", "gbrpf32le", "-compression", "0",
           os.path.join(out, "float.exr"))

    # 10-bit 4:2:2 limited YUV, 8x4 (untagged matrix, height < 720):
    # Y = 940 (white), Cr = 960 (+0.5), Cb alternating 412 / 612 (-/+ 100/896).
    write_y4m_422p10(os.path.join(out, "yuv422p10.y4m"), 8, 4, 2, 940, 412, 612, 960)

    # ProRes 422 10-bit, BT.709 tagged, limited range: 24 frames of white at 24 fps,
    # plus a 48 kHz 24-bit stereo PCM track (1 s, constant 0.25 / -0.25).
    ffmpeg("-f", "lavfi", "-i", "color=c=white:s=128x72:r=24:d=1",
           "-f", "lavfi", "-i", "aevalsrc=0.25|-0.25:s=48000:d=1",
           "-vf", "setparams=color_primaries=bt709:color_trc=bt709:colorspace=bt709:range=tv",
           "-c:v", "prores_ks", "-profile:v", "2", "-pix_fmt", "yuv422p10le",
           "-c:a", "pcm_s24le", "-shortest",
           os.path.join(out, "prores_white_709.mov"))

    # Untagged ProRes at 23.976 (drop-frame rate), 10 frames of mid grey.
    ffmpeg("-f", "lavfi", "-i", "color=c=0x808080:s=1280x720:r=24000/1001", "-frames:v", "10",
           "-c:v", "prores_ks", "-profile:v", "2", "-pix_fmt", "yuv422p10le",
           os.path.join(out, "prores_grey_23976.mov"))

    # Seeking: 48 frames at 23.976 whose luma rises with the frame number
    # (Y = 16 + 4 N), MPEG-4 with a 12-frame GOP and B-frames, so a seek has to
    # land on a key frame and decode forward in presentation order.
    ffmpeg("-f", "lavfi", "-i", "nullsrc=s=160x90:r=24000/1001,format=yuv420p,geq=lum=16+4*N:cb=128:cr=128",
           "-frames:v", "48", "-c:v", "mpeg4", "-g", "12", "-bf", "2", "-q:v", "2",
           os.path.join(out, "seek_ramp_23976.mov"))

    # 44.1 kHz 24-bit stereo, 1 s, 1 kHz sine at amplitude 0.5.
    ffmpeg("-f", "lavfi", "-i", "aevalsrc=0.5*sin(2*PI*1000*t)|0.5*sin(2*PI*1000*t):s=44100:d=1",
           "-c:a", "pcm_s24le", os.path.join(out, "sine_44k1_stereo.wav"))

    # 48 kHz 24-bit 7.1, 1 s, channel k (FFmpeg order FL FR FC LFE BL BR SL SR) = 0.1 * (k + 1).
    ffmpeg("-f", "lavfi", "-i", "aevalsrc=0.1|0.2|0.3|0.4|0.5|0.6|0.7|0.8:s=48000:d=1:channel_layout=7.1",
           "-c:a", "pcm_s24le", os.path.join(out, "dc_48k_71.wav"))

    # 48 kHz 24-bit mono, 1 s, constant 0.05 (an HI or VI-N track).
    ffmpeg("-f", "lavfi", "-i", "aevalsrc=0.05:s=48000:d=1", "-c:a", "pcm_s24le", os.path.join(out, "hi_mono.wav"))

    # 48 kHz 24-bit 5.1, 2 s, each channel a distinct constant.
    ffmpeg("-f", "lavfi", "-i", "aevalsrc=0.1|0.2|0.3|0.4|0.5|0.6:s=48000:d=2:channel_layout=5.1(side)",
           "-c:a", "pcm_s24le", os.path.join(out, "dc_48k_51.wav"))


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    main(sys.argv[1])
