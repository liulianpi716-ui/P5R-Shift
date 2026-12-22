from pathlib import Path

root = Path(__file__).resolve().parents[1]
source = (root / "tools/shaders/present/overlay.frag").read_bytes()
asset = (root / "games/p5r/assets/controls/overlay.frag").read_bytes()
assert source == asset, "packaged overlay shader differs from the game shader"
print("overlay shader asset matches byte for byte")
