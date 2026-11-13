import urllib.request
import ssl
import os
import math
import random

try:
    from PIL import Image
except ImportError:
    print("Pillow not found, installing via pip...")
    import subprocess
    import sys
    subprocess.check_call([sys.executable, "-m", "pip", "install", "pillow"])
    from PIL import Image

def get_tiles():
    tile_dir = os.path.join(os.path.dirname(os.path.abspath(__file__)), "tiles_cache")
    if not os.path.exists(tile_dir):
        os.makedirs(tile_dir)
        
    ctx = ssl.create_default_context()
    ctx.check_hostname = False
    ctx.verify_mode = ssl.CERT_NONE
    
    tiles = {}
    missing_count = 0
    for y in range(8):
        for x in range(8):
            tile_path = os.path.join(tile_dir, f"tile_3_{y}_{x}.png")
            if not os.path.exists(tile_path):
                missing_count += 1
            tiles[(x, y)] = tile_path
            
    if missing_count > 0:
        print(f"Downloading {missing_count} missing tiles from NASA GIBS...")
        for y in range(8):
            for x in range(8):
                tile_path = tiles[(x, y)]
                if not os.path.exists(tile_path):
                    url = f"https://gibs.earthdata.nasa.gov/wmts/epsg3857/best/VIIRS_Black_Marble/default/GoogleMapsCompatible_Level8/3/{y}/{x}.png"
                    req = urllib.request.Request(url, headers={'User-Agent': 'Mozilla/5.0'})
                    with urllib.request.urlopen(req, context=ctx) as r:
                        with open(tile_path, "wb") as f:
                            f.write(r.read())
                            
    print("All 64 tiles are ready.")
    return tiles

def process_and_sample_lights(tiles):
    print("Assembling master image...")
    master = Image.new("RGB", (2048, 2048))
    for y in range(8):
        for x in range(8):
            tile_img = Image.open(tiles[(x, y)])
            master.paste(tile_img, (x * 256, y * 256))
            
    print("Extracting illuminated pixels...")
    pixels = master.load()
    candidates = []
    
    for py in range(2048):
        y_merc = py / 2048.0
        val = math.exp(2.0 * math.pi * (0.5 - y_merc))
        lat_rad = 2.0 * (math.atan(val) - math.pi / 4.0)
        lat = math.degrees(lat_rad)
        
        # Exclude polar regions
        if lat < -60.0 or lat > 75.0:
            continue
            
        for px in range(2048):
            lon = -180.0 + (px / 2048.0) * 360.0
            r, g, b = pixels[px, py]
            brightness = int(0.299 * r + 0.587 * g + 0.114 * b)
            # Threshold >= 24: capture authentic county/township lights for zoomed-in LOD layer
            if brightness >= 24:
                candidates.append({
                    'lat': lat,
                    'lon': lon,
                    'br': brightness,
                    'px': px,
                    'py': py
                })
                
    print(f"Total candidate pixels (br >= 24): {len(candidates)}")
    candidates.sort(key=lambda item: item['br'], reverse=True)
    
    suppressed = bytearray(2048 * 2048)
    
    # Tier 1: 800 Top Mega-Metropolitan Cores (Tokyo, Shanghai, NYC, London, Pearl River Delta, etc.)
    # Spacing radius = 2 pixels (~40km): preserves authentic clusters of sparkling golden hubs without solid merge
    tier1 = []
    for c in candidates:
        if len(tier1) >= 800:
            break
        if c['br'] < 130:
            break
        idx = c['py'] * 2048 + c['px']
        if suppressed[idx]:
            continue
        tier1.append(c)
        px, py = c['px'], c['py']
        for dy in range(-2, 3):
            for dx in range(-2, 3):
                if dx*dx + dy*dy <= 4:
                    nx, ny = px + dx, py + dy
                    if 0 <= nx < 2048 and 0 <= ny < 2048:
                        suppressed[ny * 2048 + nx] = 1
                        
    print(f"Tier 1 (Mega Metros) selected: {len(tier1)}, min br: {tier1[-1]['br']}")
    
    # Tier 2: 1800 Regional Cities & Provincial Capitals
    # Spacing radius = 3 pixels (~60km)
    tier2 = []
    for c in candidates:
        if len(tier2) >= 1800:
            break
        if c['br'] < 65:
            break
        idx = c['py'] * 2048 + c['px']
        if suppressed[idx]:
            continue
        tier2.append(c)
        px, py = c['px'], c['py']
        for dy in range(-3, 4):
            for dx in range(-3, 4):
                if dx*dx + dy*dy <= 9:
                    nx, ny = px + dx, py + dy
                    if 0 <= nx < 2048 and 0 <= ny < 2048:
                        suppressed[ny * 2048 + nx] = 1
                        
    print(f"Tier 2 (Major Cities) selected: {len(tier2)}, min br: {tier2[-1]['br']}")
    
    # Tier 3: 2000 Crisp Towns & Highways
    # Spacing radius = 4 pixels (~80km)
    tier3_pool = []
    for c in candidates:
        idx = c['py'] * 2048 + c['px']
        if not suppressed[idx] and c['br'] >= 30:
            tier3_pool.append(c)
            
    random.seed(42)
    keys = [-math.log(random.random()) / (c['br'] ** 0.8) for c in tier3_pool]
    sorted_t3 = [x for _, x in sorted(zip(keys, tier3_pool), key=lambda p: p[0])]
    
    tier3 = []
    for c in sorted_t3:
        if len(tier3) >= 2000:
            break
        idx = c['py'] * 2048 + c['px']
        if suppressed[idx]:
            continue
        tier3.append(c)
        px, py = c['px'], c['py']
        for dy in range(-4, 5):
            for dx in range(-4, 5):
                if dx*dx + dy*dy <= 16:
                    nx, ny = px + dx, py + dy
                    if 0 <= nx < 2048 and 0 <= ny < 2048:
                        suppressed[ny * 2048 + nx] = 1
                        
    print(f"Tier 3 (Towns & Roads) selected: {len(tier3)}")
    
    # Tier 4: 14000 High-Resolution Zoom-In Detail Lights (Counties, Towns, Urban Peripheries)
    # Mark exact pixels already picked in T1/T2/T3 to prevent exact duplicates
    picked_mask = bytearray(2048 * 2048)
    for c in tier1 + tier2 + tier3:
        picked_mask[c['py'] * 2048 + c['px']] = 1
        
    tier4_pool = [c for c in candidates if not picked_mask[c['py'] * 2048 + c['px']]]
    random.seed(108)
    keys4 = [-math.log(random.random()) / (c['br'] ** 1.15) for c in tier4_pool]
    sorted_t4 = [x for _, x in sorted(zip(keys4, tier4_pool), key=lambda p: p[0])]
    tier4 = sorted_t4[:14000]
    print(f"Tier 4 (Zoom-In High-Res Details) selected: {len(tier4)}")
    
    all_points = tier1 + tier2 + tier3 + tier4
    print(f"Total LOD light points: {len(all_points)}")
    return tier1, tier2, tier3, tier4

def write_header(tier1, tier2, tier3, tier4):
    header_path = os.path.join(
        os.path.dirname(os.path.dirname(os.path.abspath(__file__))), 
        "src", "core", "light_points_data.h"
    )
    
    all_points = tier1 + tier2 + tier3 + tier4
    
    cpp_lines = [
        "#ifndef LIGHT_POINTS_DATA_H",
        "#define LIGHT_POINTS_DATA_H",
        "",
        "// Authentic NASA Black Marble Golden Amber Light Dataset with Zoom-LOD",
        f"// Tier 1 (0 .. {len(tier1)-1}): Mega-Metropolitan Cores (White-hot Golden Core)",
        f"// Tier 2 ({len(tier1)} .. {len(tier1)+len(tier2)-1}): Major Regional Cities (Champagne Gold)",
        f"// Tier 3 ({len(tier1)+len(tier2)} .. {len(tier1)+len(tier2)+len(tier3)-1}): Crisp Towns & Road Corridors (Warm Amber)",
        f"// Tier 4 ({len(tier1)+len(tier2)+len(tier3)} .. {len(all_points)-1}): High-Res Zoom-In Detail Layer (Revealed when zoomed in)",
        "",
        "struct LightPoint {",
        "    float sinLat;",
        "    float cosLat;",
        "    float sinLon;",
        "    float cosLon;",
        "};",
        "",
        "const LightPoint light_points[] = {"
    ]
    
    pt_lines = []
    for p in all_points:
        lat_rad = math.radians(p['lat'])
        lon_rad = math.radians(p['lon'])
        sin_lat = math.sin(lat_rad)
        cos_lat = math.cos(lat_rad)
        sin_lon = math.sin(lon_rad)
        cos_lon = math.cos(lon_rad)
        pt_lines.append(f"    {{{sin_lat:.6f}f, {cos_lat:.6f}f, {sin_lon:.6f}f, {cos_lon:.6f}f}}")
        
    cpp_lines.append(",\n".join(pt_lines))
    cpp_lines.append("};")
    cpp_lines.append("")
    cpp_lines.append(f"const int light_tier1_count = {len(tier1)};")
    cpp_lines.append(f"const int light_tier2_count = {len(tier1) + len(tier2)};")
    cpp_lines.append(f"const int light_tier3_count = {len(tier1) + len(tier2) + len(tier3)};")
    cpp_lines.append(f"const int light_points_count = {len(all_points)};")
    cpp_lines.append("")
    cpp_lines.append("#endif")
    cpp_lines.append("")
    
    with open(header_path, "w", encoding="utf-8") as f:
        f.write("\n".join(cpp_lines))
        
    print(f"Successfully generated {header_path} with {len(all_points)} LOD points.")

if __name__ == "__main__":
    try:
        tiles = get_tiles()
        tier1, tier2, tier3, tier4 = process_and_sample_lights(tiles)
        write_header(tier1, tier2, tier3, tier4)
    except Exception as e:
        import traceback
        traceback.print_exc()
