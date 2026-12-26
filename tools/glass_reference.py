"""Independent RGB reference for Glyph glass in guest screenshot tests."""
from functools import lru_cache


def backdrop(pixels, width, rect):
    """Return a sampler of Lumen's 21×21 box filter with edge replication.

    Input is tightly packed RGB (an unobstructed guest frame or wallpaper).
    Use integer sums, not Pillow's rounded box filter. At radius 10, the
    renderer's fixed-point reciprocal is ceil(65536/21).
    """
    left, top, w, h = rect

    def mean(samples):
        return tuple(sum(channel)*3121 >> 16 for channel in zip(*samples))

    @lru_cache(maxsize=4096)
    def horizontal(x, y):
        row = y * width
        start = (row + max(left, x-10))*3
        end = (row + min(left+w, x+11))*3
        colors = [pixels[k:k+3] for k in range(start, end, 3)]
        return mean([colors[0]] * max(0, left+10-x) + colors +
                    [colors[-1]] * max(0, x+11-left-w))

    def sample(x, y):
        return mean(horizontal(x, min(top+h-1, max(top, j))) for j in range(y-10, y+11))

    return sample


def material(base, t, behind, ink=(0, 0, 0), alpha=0):
    """An optional straight-alpha icon over the body, then over the blur."""
    layer = [(c*(256-t)+128)//256 for c in base]
    through = (t*(256-alpha-(alpha >> 7))+128)//256
    return tuple((color*alpha + bg*(255-alpha))//255 + under*through//256
                 for color, bg, under in zip(ink, layer, behind))


def paper(light):
    return (245, 248, 254) if light else (17, 23, 40)


def canvas(light, behind, ink=(0, 0, 0), alpha=0):
    return material(paper(light),
                    51 if light else 58, behind, ink, alpha)
