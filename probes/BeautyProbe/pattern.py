"""Synthetic fixtures only. Never serialize captured window pixels."""
import subprocess
from dataclasses import dataclass

import imageio_ffmpeg
from PIL import Image, ImageChops, ImageDraw

SIZE = (480, 270)
CORNERS = ((48,54), (416,54), (48,200), (416,200))


@dataclass(frozen=True)
class Reading:
    frame: int
    delta: int


def checksum(index):
    return (index ^ (index >> 4) ^ (index >> 8) ^ 10) & 15


def frame(index, fps=30):
    if not 0 <= index <= 4095:
        raise ValueError('frame number out of range')
    img = Image.new('RGB', SIZE, (38,)*3)
    for x, y in CORNERS:
        img.paste((238, 0, 238), (x, y, x+16, y+16))
    code = index << 4 | checksum(index)
    for bit in range(16):
        x = 80 + bit*20
        for row, y in enumerate((80,112)):
            level = 235 if ((code >> bit) & 1) ^ row else 18
            img.paste((level,)*3, (x, y, x+20, y+24))
    for x in (120,270):
        img.paste((88,)*3, (x,150,x+90,200))
    draw = ImageDraw.Draw(img)
    draw.text((80,53), f'PotTrace    frame {index:04}    {index//fps:02}s + {index%fps:02}/{fps}', fill='white')
    draw.text((120,211), 'Signal                                     Reference', fill='white')
    for i in range(10):
        img.paste((i*24+16,)*3, (80+i*32,232,112+i*32,248))
    return img


def read(image):
    # Locate the synthetic chart inside the player client, including matte bars.
    if image.width > 720:
        image = image.resize((720, round(720*image.height/image.width)), Image.Resampling.NEAREST)
    r, g, b = image.convert('RGB').split()
    mask = ImageChops.subtract(ImageChops.darker(r,b), g).point(lambda x: 255 if x > 136 else 0)
    box = mask.getbbox()
    if not box:
        raise ValueError('test markers missing')
    left, top, right, bottom = box
    sx, sy = (right-left)/384, (bottom-top)/162
    if sx < 0.6 or abs(sx/sy - 1) > 0.04:
        raise ValueError('test chart hidden or distorted')

    def sample(x, y, channel=g):
        px, py = round(left + sx*(x-48)), round(top + sy*(y-54))
        levels = [channel.getpixel((px+i,py+j)) for i in (-1,0,1) for j in (-1,0,1)]
        if max(levels) - min(levels) > 15:
            raise ValueError('noisy sample')
        return round(sum(levels)/len(levels))

    if any(sample(x+8,y+8,mask) < 240 for x,y in CORNERS):
        raise ValueError('missing test corner')
    code = 0
    for bit in range(16):
        x = 90 + 20*bit
        a, b = sample(x, 92), sample(x, 124)
        if min(a,b) > 55 or max(a,b) < 200:
            raise ValueError('frame code obscured')
        code |= int(a > b) << bit
    index = code >> 4
    if code & 15 != checksum(index):
        raise ValueError('invalid frame checksum')
    signal, reference = sample(165,175), sample(315,175)
    if abs(reference-88) > 10 or not 73 <= signal <= 214:
        raise ValueError('incorrect test patch or reference')
    return Reading(index, signal-reference)


def make_video(path, fps=30, seconds=45):
    if fps not in (30,60) or not 0 < seconds*fps <= 4096:
        raise ValueError('unsupported test duration or rate')
    # 16:9 calibration pattern with no audio stream. Keep all inputs synthetic.
    args = [imageio_ffmpeg.get_ffmpeg_exe(), '-nostdin','-n','-loglevel','error',
            '-f','rawvideo','-pixel_format','rgb24','-s','480x270','-r',str(fps),'-i','-',
            '-vf','scale=1920:1080:flags=neighbor:out_color_matrix=bt709',
            '-an','-c:v','libx264','-preset','ultrafast','-crf','15','-pix_fmt','yuv420p',
            '-colorspace','bt709','-color_primaries','bt709','-color_trc','bt709',str(path)]
    with subprocess.Popen(args, stdin=subprocess.PIPE) as encoder:
        try:
            for index in range(fps*seconds):
                encoder.stdin.write(frame(index,fps).tobytes())
            encoder.stdin.close()
            if encoder.wait(timeout=45):
                raise RuntimeError('encoding failed')
        finally:
            if encoder.poll() is None:
                encoder.kill()
