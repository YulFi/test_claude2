#!/usr/bin/env python3
"""
Tile Downloader Utility

Downloads map tiles from a tile server and saves them in Z/X/Y.png structure
for use with LocalTileProvider.

Usage:
    python download_tiles.py --output ./local_tiles --zoom 0-5 --bbox -180,-85,180,85

Requirements:
    pip install requests tqdm
"""

import os
import sys
import argparse
import requests
import time
import math
from typing import Tuple
from pathlib import Path

try:
    from tqdm import tqdm
    HAS_TQDM = True
except ImportError:
    HAS_TQDM = False
    print("Install 'tqdm' for progress bars: pip install tqdm")


def lat_lon_to_tile(lat: float, lon: float, zoom: int) -> Tuple[int, int]:
    """Convert latitude/longitude to tile coordinates"""
    lat_rad = math.radians(lat)
    n = 2.0 ** zoom
    x = int((lon + 180.0) / 360.0 * n)
    y = int((1.0 - math.asinh(math.tan(lat_rad)) / math.pi) / 2.0 * n)
    return x, y


def get_tile_bbox(zoom: int, bbox: Tuple[float, float, float, float]) -> Tuple[int, int, int, int]:
    """Get tile range for a bounding box at given zoom level"""
    min_lon, min_lat, max_lon, max_lat = bbox

    # In tile coordinates: y=0 is north (max_lat), y=max is south (min_lat)
    x_min, y_min = lat_lon_to_tile(max_lat, min_lon, zoom)
    x_max, y_max = lat_lon_to_tile(min_lat, max_lon, zoom)

    # Clamp to valid tile range
    n = 2 ** zoom
    x_min = max(0, min(x_min, n - 1))
    x_max = max(0, min(x_max, n - 1))
    y_min = max(0, min(y_min, n - 1))
    y_max = max(0, min(y_max, n - 1))

    return x_min, y_min, x_max, y_max


def download_tile(url: str, output_path: Path, user_agent: str, timeout: int = 10, retry: int = 3, verbose: bool = False) -> bool:
    """Download a single tile with retry logic"""
    headers = {'User-Agent': user_agent}
    for attempt in range(retry):
        try:
            if verbose and attempt > 0:
                print(f"\n  Retry {attempt + 1}/{retry} for {url}")
            response = requests.get(url, headers=headers, timeout=timeout)
            if response.status_code == 200:
                output_path.parent.mkdir(parents=True, exist_ok=True)
                with open(output_path, 'wb') as f:
                    f.write(response.content)
                if verbose:
                    print(f"  ✓ Downloaded: {url}")
                return True
            elif response.status_code == 404:
                if verbose:
                    print(f"  - Not found (404): {url}")
                return False  # Tile doesn't exist
            elif response.status_code == 403:
                print(f"\n⚠ Access forbidden (403): {url}")
                print("  This may indicate:")
                print("  - Missing or invalid User-Agent")
                print("  - Rate limiting from server")
                print("  - Server blocking automated downloads")
                return False
            elif response.status_code == 429:
                print(f"\n⚠ Rate limited (429): {url}")
                print("  Increase --delay value to slow down requests")
                time.sleep(2.0 * (attempt + 1))
            else:
                if attempt == retry - 1:
                    print(f"\n✗ Failed {url}: HTTP {response.status_code}")
                time.sleep(0.5 * (attempt + 1))
        except requests.exceptions.Timeout:
            if attempt == retry - 1:
                print(f"\n✗ Timeout: {url}")
            time.sleep(1 * (attempt + 1))
        except requests.exceptions.RequestException as e:
            if attempt == retry - 1:
                print(f"\n✗ Error downloading {url}: {e}")
            time.sleep(1 * (attempt + 1))
    return False


def count_tiles(zoom_range, bbox: Tuple[float, float, float, float]) -> int:
    """Count total tiles to download"""
    total = 0
    for zoom in zoom_range:
        x_min, y_min, x_max, y_max = get_tile_bbox(zoom, bbox)
        total += (x_max - x_min + 1) * (y_max - y_min + 1)
    return total


def download_tiles(
    output_dir: str,
    zoom_range,
    bbox: Tuple[float, float, float, float],
    tile_server: str,
    user_agent: str,
    delay: float = 0.0,
    skip_existing: bool = True,
    verbose: bool = False
):
    """Download tiles for specified zoom levels and bounding box"""

    # Count total tiles
    total_tiles = count_tiles(zoom_range, bbox)
    print(f"Total tiles to download: {total_tiles:,}")

    output_path = Path(output_dir)
    downloaded = 0
    skipped = 0
    failed = 0

    # Setup progress bar
    if HAS_TQDM:
        pbar = tqdm(total=total_tiles, unit='tile')
    else:
        print("Starting download...")

    for zoom in zoom_range:
        x_min, y_min, x_max, y_max = get_tile_bbox(zoom, bbox)

        for x in range(x_min, x_max + 1):
            for y in range(y_min, y_max + 1):
                # Build file path
                tile_path = output_path / str(zoom) / str(x) / f"{y}.png"

                # Skip if exists
                if skip_existing and tile_path.exists():
                    skipped += 1
                    if HAS_TQDM:
                        pbar.update(1)
                    continue

                # Build URL
                url = tile_server.format(z=zoom, x=x, y=y)

                # Download
                if download_tile(url, tile_path, user_agent, verbose=verbose):
                    downloaded += 1
                else:
                    failed += 1

                if HAS_TQDM:
                    pbar.update(1)
                    pbar.set_postfix({
                        'downloaded': downloaded,
                        'skipped': skipped,
                        'failed': failed
                    })

                # Rate limiting
                if delay > 0:
                    time.sleep(delay)

    if HAS_TQDM:
        pbar.close()

    print(f"\nDownload complete!")
    print(f"  Downloaded: {downloaded:,}")
    print(f"  Skipped: {skipped:,}")
    print(f"  Failed: {failed:,}")
    print(f"  Total: {total_tiles:,}")
    print(f"\nTiles saved to: {output_path.absolute()}")


def parse_bbox(bbox_str: str) -> Tuple[float, float, float, float]:
    """Parse bounding box string: min_lon,min_lat,max_lon,max_lat"""
    parts = [float(x.strip()) for x in bbox_str.split(',')]
    if len(parts) != 4:
        raise ValueError("Bounding box must be: min_lon,min_lat,max_lon,max_lat")
    return tuple(parts)


def parse_zoom_range(zoom_str: str):
    """Parse zoom range: '5' or '0-5' or '3,5,7'"""
    if '-' in zoom_str:
        start, end = map(int, zoom_str.split('-'))
        return range(start, end + 1)
    elif ',' in zoom_str:
        # Return list for comma-separated values (still iterable)
        return sorted([int(x.strip()) for x in zoom_str.split(',')])
    else:
        z = int(zoom_str)
        return range(z, z + 1)


def estimate_size(zoom_range, bbox: Tuple[float, float, float, float], avg_tile_size: int = 50) -> str:
    """Estimate download size in human-readable format"""
    total_tiles = count_tiles(zoom_range, bbox)
    total_kb = total_tiles * avg_tile_size

    if total_kb < 1024:
        return f"{total_kb} KB"
    elif total_kb < 1024 * 1024:
        return f"{total_kb / 1024:.1f} MB"
    else:
        return f"{total_kb / 1024 / 1024:.1f} GB"


def main():
    parser = argparse.ArgumentParser(
        description='Download map tiles for LocalTileProvider',
        formatter_class=argparse.RawDescriptionHelpFormatter,
        epilog="""
Examples:
  # Download zoom 0-5 for entire world
  python download_tiles.py --output ./tiles --zoom 0-5

  # Download zoom 10-12 for specific region (New York area)
  python download_tiles.py --output ./tiles --zoom 10-12 --bbox -74.3,-40.5,-73.7,-40.9

  # Download specific zoom levels with rate limiting
  python download_tiles.py --output ./tiles --zoom 5,7,9 --delay 0.1

Tile Servers:
  OpenStreetMap: https://tile.openstreetmap.org/{z}/{x}/{y}.png (default)
  Mapbox: https://api.mapbox.com/v4/mapbox.satellite/{z}/{x}/{y}.png?access_token=YOUR_TOKEN

Note: Respect tile server terms of service and rate limits!
        """
    )

    parser.add_argument(
        '--output', '-o',
        default='./local_tiles',
        help='Output directory for tiles (default: ./local_tiles)'
    )

    parser.add_argument(
        '--zoom', '-z',
        default='0-5',
        help='Zoom levels to download: single (5), range (0-5), or list (3,5,7) (default: 0-5)'
    )

    parser.add_argument(
        '--bbox', '-b',
        default='-180,-85,180,85',
        help='Bounding box: min_lon,min_lat,max_lon,max_lat (default: whole world)'
    )

    parser.add_argument(
        '--server', '-s',
        default='https://tile.openstreetmap.org/{z}/{x}/{y}.png',
        help='Tile server URL template (default: OpenStreetMap)'
    )

    parser.add_argument(
        '--delay', '-d',
        type=float,
        default=0.1,
        help='Delay between requests in seconds (default: 0.1)'
    )

    parser.add_argument(
        '--user-agent', '-u',
        default='LocalTileDownloader/1.0',
        help='User agent string (default: LocalTileDownloader/1.0)'
    )

    parser.add_argument(
        '--skip-existing',
        action='store_true',
        default=True,
        help='Skip already downloaded tiles (default: True)'
    )

    parser.add_argument(
        '--estimate',
        action='store_true',
        help='Estimate download size and exit'
    )

    parser.add_argument(
        '--verbose', '-v',
        action='store_true',
        help='Verbose output (show each tile download)'
    )

    args = parser.parse_args()

    # Parse arguments
    try:
        zoom_range = parse_zoom_range(args.zoom)
        bbox = parse_bbox(args.bbox)
    except ValueError as e:
        print(f"Error: {e}")
        sys.exit(1)

    # Show configuration
    print("=" * 60)
    print("Tile Download Configuration")
    print("=" * 60)
    print(f"Output directory: {args.output}")
    print(f"Zoom levels: {list(zoom_range)}")
    print(f"Bounding box: {bbox}")
    print(f"Tile server: {args.server}")
    print(f"Delay: {args.delay}s")
    print(f"Skip existing: {args.skip_existing}")
    print("=" * 60)

    # Estimate
    estimated_size = estimate_size(zoom_range, bbox)
    print(f"Estimated download size: ~{estimated_size}")
    print("=" * 60)

    if args.estimate:
        sys.exit(0)

    # Confirm
    try:
        response = input("\nProceed with download? [y/N]: ")
        if response.lower() not in ['y', 'yes']:
            print("Download cancelled.")
            sys.exit(0)
    except KeyboardInterrupt:
        print("\nDownload cancelled.")
        sys.exit(0)

    # Download
    print()
    try:
        download_tiles(
            output_dir=args.output,
            zoom_range=zoom_range,
            bbox=bbox,
            tile_server=args.server,
            user_agent=args.user_agent,
            delay=args.delay,
            skip_existing=args.skip_existing,
            verbose=args.verbose
        )
    except KeyboardInterrupt:
        print("\n\n⚠ Download interrupted by user")
        sys.exit(1)


if __name__ == '__main__':
    main()
