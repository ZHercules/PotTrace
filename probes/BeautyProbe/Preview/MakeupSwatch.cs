using System.Windows.Media;
using System.Windows.Media.Imaging;

namespace PotTrace.BeautyPreview;

// Original, generated sample under one fixed light. Never use a decoded
// frame or a user's face for the cards. Samples illustrate the full finish
// even when the effect or its material strength is currently at zero.
internal static class MakeupSwatch
{
    internal static BitmapSource Render(uint rgb, string finish)
    {
        var (texture, gloss, width, sparkle) = finish switch
        {
            "哑光" => (.075, .015, 2, 0),
            "雾面" or "柔雾" or "粉雾" => (.015, .035, 3, 0),
            "丝绒" => (.045, .14, 4, 0),
            "缎面" => (.055, .32, 7, 0),
            "奶油" or "奶油肌" => (.012, .48, 6, 0),
            "水光" or "水润" or "水光肌" => (.025, .74, 19, 0),
            "镜面" or "玻璃肌" => (.03, .98, 49, 0),
            "珠光" or "珠光肌" => (.04, .35, 11, 1),
            "闪粉" => (.035, .3, 10, 2),
            "金属" => (.09, .85, 10, 3),
            "光泽肌" => (.02, .58, 12, 0),
            "柔光" => (.01, .41, 4, 0),
            "自然阴影" => (.065, .05, 3, 0),
            "自然肌" => (.055, .18, 7, 0),
            _ => throw new ArgumentOutOfRangeException(nameof(finish))
        };
        const int w = 136, h = 36;
        var pixels = new byte[w * h * 4];
        var grain = new Random(17);
        for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
        {
            double u = (x + .5) * 2 / w - 1, v = (y + .5) * 2 / h - 1;
            double r = u * u * u * u + v * v;
            if (r >= 1) continue;
            double noise = grain.NextDouble();
            double diffuse = .66 + .41 * Math.Sqrt(1 - r) - .11 * v + texture * (2 * noise - 1);
            double line = v + .36 - .25 * u * u;
            double specular = gloss * Math.Exp(-width * line * line - 1.65 * (u + .18) * (u + .18));
            specular += sparkle switch
            {
                1 when noise > .91 => .34,
                2 when noise > .955 => .96,
                3 => .13 * Math.Cos(v * 11),
                _ => 0
            };
            int offset = 4 * (y * w + x);
            for (int i = 0; i < 3; i++)
            {
                double channel = ((rgb >> (i * 8)) & 255) * diffuse;
                pixels[offset + i] = (byte)Math.Clamp(channel + (255 - channel) * specular, 0, 255);
            }
            pixels[offset + 3] = (byte)Math.Min(255, (1 - r) * 2400);
        }
        var sample = BitmapSource.Create(w, h, 96, 96, PixelFormats.Bgra32, null, pixels, w * 4);
        sample.Freeze();
        return sample;
    }
}
