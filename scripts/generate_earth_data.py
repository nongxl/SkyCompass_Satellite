import urllib.request
import ssl
import json
import math
import os

def rdp(points, epsilon):
    if len(points) < 3:
        return points
    dmax = 0.0
    index = 0
    end = len(points) - 1
    (x1, y1) = points[0]
    (x2, y2) = points[end]
    dx = x2 - x1
    dy = y2 - y1
    norm = math.hypot(dx, dy)
    for i in range(1, end):
        (x, y) = points[i]
        dist = math.hypot(x - x1, y - y1) if norm == 0 else abs(dy * x - dx * y + x2 * y1 - y2 * x1) / norm
        if dist > dmax:
            index = i
            dmax = dist
    if dmax > epsilon:
        rec1 = rdp(points[:index+1], epsilon)
        rec2 = rdp(points[index:], epsilon)
        return rec1[:-1] + rec2
    else:
        return [points[0], points[end]]

def simplify_polygon(poly, epsilon):
    if poly[0] != poly[-1]:
        poly.append(poly[0])
    half = len(poly) // 2
    part1 = rdp(poly[:half+1], epsilon)
    part2 = rdp(poly[half:], epsilon)
    res = part1[:-1] + part2
    return res if len(res) >= 4 else []

def main():
    script_dir = os.path.dirname(os.path.abspath(__file__))
    header_path = os.path.join(script_dir, "..", "src", "core", "earth_data.h")
    local_geojson = os.path.join(script_dir, "ne_50m_land.geojson")
    
    if os.path.exists(local_geojson):
        print(f"Loading local {local_geojson}...")
        with open(local_geojson, "r", encoding="utf-8") as f:
            data = json.load(f)
    else:
        url = "https://raw.githubusercontent.com/nvkelso/natural-earth-vector/master/geojson/ne_50m_land.geojson"
        print(f"Fetching {url}...")
        ctx = ssl.create_default_context()
        ctx.check_hostname = False
        ctx.verify_mode = ssl.CERT_NONE
        req = urllib.request.Request(url, headers={'User-Agent': 'Mozilla/5.0'})
        with urllib.request.urlopen(req, context=ctx, timeout=30) as r:
            data = json.loads(r.read().decode('utf-8'))
        
    raw_polys = []
    for feat in data['features']:
        geom = feat['geometry']
        t = geom['type']
        if t == 'Polygon':
            raw_polys.append(geom['coordinates'][0])
        elif t == 'MultiPolygon':
            for p in geom['coordinates']:
                raw_polys.append(p[0])
                
    print(f"Raw polygons extracted: {len(raw_polys)}")
    
    # Epsilon = 0.20 degrees (~22km precision, smooth coastlines, retains all visual islands)
    eps = 0.20
    valid_polys = []
    total_pts = 0
    
    for poly in raw_polys:
        lons = [p[0] for p in poly]
        lats = [p[1] for p in poly]
        span_lon = max(lons) - min(lons)
        span_lat = max(lats) - min(lats)
        max_span = max(span_lon, span_lat)
        # Skip micro rocks (< 0.20 deg / ~20km, < 0.25 pixel on screen)
        # 0.20 deg safely preserves Hawaii (Oahu/Maui/Kauai/Big Island), Taiwan, Hainan, Jeju, Crete, Cyprus, etc.
        if max_span < 0.20:
            continue
        sim = simplify_polygon(poly, eps)
        if len(sim) >= 4:
            valid_polys.append(sim)
            total_pts += len(sim)
            
    print(f"Simplified into {len(valid_polys)} paths with {total_pts} points.")
    
    # Generate C++ header
    cpp_lines = [
        "#ifndef EARTH_DATA_H",
        "#define EARTH_DATA_H",
        "",
        "struct MapPoint {",
        "    float sinLat;",
        "    float cosLat;",
        "    float sinLon;",
        "    float cosLon;",
        "    float latRad;",
        "};",
        "",
        "struct MapPath { int length; const MapPoint* points; };",
        ""
    ]
    
    for i, poly in enumerate(valid_polys):
        cpp_lines.append(f"const MapPoint map_path_{i}[] = {{")
        pt_lines = []
        for pt in poly:
            lon, lat = pt[0], pt[1]
            lat_rad = math.radians(lat)
            lon_rad = math.radians(lon)
            sin_lat = math.sin(lat_rad)
            cos_lat = math.cos(lat_rad)
            sin_lon = math.sin(lon_rad)
            cos_lon = math.cos(lon_rad)
            pt_lines.append(f"    {{{sin_lat:.6f}f, {cos_lat:.6f}f, {sin_lon:.6f}f, {cos_lon:.6f}f, {lat_rad:.6f}f}}")
        cpp_lines.append(",\n".join(pt_lines))
        cpp_lines.append("};")
        cpp_lines.append("")
        
    cpp_lines.append("const MapPath world_map[] = {")
    entries = [f"    {{{len(poly)}, map_path_{i}}}" for i, poly in enumerate(valid_polys)]
    cpp_lines.append(",\n".join(entries))
    cpp_lines.append("};")
    cpp_lines.append("")
    cpp_lines.append(f"const int world_map_count = {len(valid_polys)};")
    cpp_lines.append("")
    cpp_lines.append("#endif")
    cpp_lines.append("")
    
    with open(header_path, "w", encoding="utf-8") as f:
        f.write("\n".join(cpp_lines))
        
    print(f"Successfully generated {header_path} with {len(valid_polys)} paths and {total_pts} points.")

if __name__ == "__main__":
    main()
