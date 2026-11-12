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
            # Threshold >= 35: eliminates muddy background noise, preserves deep black space
            if brightness >= 35:
                candidates.append({
                    'lat': lat,
                    'lon': lon,
                    'br': brightness,
                    'px': px,
                    'py': py
                })
                
    print(f"Total clear candidate pixels (br >= 35): {len(candidates)}")
    
    # Tier 1: All natural mega metro cores (brightness >= 160)
    # Retain natural contiguous clustering of metropolitan areas (Tokyo Bay, Yangtze Delta, Pearl River Delta, etc.)
    tier1 = [c for c in candidates if c['br'] >= 160]
    print(f"Tier 1 (Mega Metro Cores, natural clusters): {len(tier1)}")
    
    # Tier 2: 2800 Major Cities & Regional Centers from (75 <= br < 160)
    t2_pool = [c for c in candidates if 75 <= c['br'] < 160]
    random.seed(42)
    keys2 = [-math.log(random.random()) / (c['br'] ** 1.0) for c in t2_pool]
    tier2 = [x for _, x in sorted(zip(keys2, t2_pool), key=lambda p: p[0])][:2800]
    print(f"Tier 2 (Major Cities): {len(tier2)}")
    
    # Tier 3: 2800 Towns & Connected Corridors from (35 <= br < 75)
    t3_pool = [c for c in candidates if 35 <= c['br'] < 75]
    keys3 = [-math.log(random.random()) / (c['br'] ** 0.9) for c in t3_pool]
    tier3 = [x for _, x in sorted(zip(keys3, t3_pool), key=lambda p: p[0])][:2800]
    print(f"Tier 3 (Clear Towns): {len(tier3)}")
    
    all_points = tier1 + tier2 + tier3
    print(f"Total structured light points: {len(all_points)}")
    return tier1, tier2, tier3

def write_header(tier1, tier2, tier3):
    header_path = os.path.join(
        os.path.dirname(os.path.dirname(os.path.abspath(__file__))), 
        "src", "core", "light_points_data.h"
    )
    
    all_points = tier1 + tier2 + tier3
    
    cpp_lines = [
        "#ifndef LIGHT_POINTS_DATA_H",
        "#define LIGHT_POINTS_DATA_H",
        "",
        "// High-Dynamic-Range Light Point dataset",
        f"// Tier 1 (0 .. {len(tier1)-1}): Natural Mega-Metropolitan Clusters (Incandescent White Core & Warm Bloom)",
        f"// Tier 2 ({len(tier1)} .. {len(tier1)+len(tier2)-1}): Major Cities (Bright Warm-White Sparkle)",
        f"// Tier 3 ({len(tier1)+len(tier2)} .. {len(all_points)-1}): Crisp Towns & Corridors (Amber Sparkle)",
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
    cpp_lines.append(f"const int light_points_count = {len(all_points)};")
    cpp_lines.append("")
    cpp_lines.append("#endif")
    cpp_lines.append("")
    
    with open(header_path, "w", encoding="utf-8") as f:
        f.write("\n".join(cpp_lines))
        
    print(f"Successfully generated {header_path} with {len(all_points)} points.")

if __name__ == "__main__":
    try:
        tiles = get_tiles()
        tier1, tier2, tier3 = process_and_sample_lights(tiles)
        write_header(tier1, tier2, tier3)
    except Exception as e:
        import traceback
        traceback.print_exc()
