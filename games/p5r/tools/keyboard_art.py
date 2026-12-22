from PIL import Image, ImageDraw


def draw_key_arrows(atlas, arrows):
    """Draw the three combined-direction tiles from left/up/down/right masks."""
    layouts = [
        [(0, 28, 68, 37), (1, 68, 28, 37), (2, 68, 108, 37), (3, 108, 68, 37)],
        [(0, 38, 68, 54), (3, 98, 68, 54)],
        [(1, 68, 38, 54), (2, 68, 98, 54)],
    ]
    for tile, layout in enumerate(layouts, 37):
        x, y = tile % 7 * 144 + 4, tile // 7 * 144 + 4
        cell = Image.new("RGBA", (136, 136))
        ImageDraw.Draw(cell).rounded_rectangle((3, 3, 132, 132), radius=18, fill=(15, 18, 25, 245))
        for direction, cx, cy, size in layout:
            mask = arrows[direction]
            bounds = mask.getbbox()
            if not bounds:
                raise ValueError("empty arrow mask")
            mask = mask.crop(bounds)
            mask.thumbnail((size, size), Image.Resampling.LANCZOS)
            cell.paste((250, 250, 250, 255), (cx - mask.width // 2, cy - mask.height // 2), mask)
        atlas.paste(cell, (x, y))
