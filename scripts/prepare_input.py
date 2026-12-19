#!/usr/bin/env python3
"""
Φορτώνει οποιαδήποτε εικόνα, την κάνει grayscale, center-crop σε τετράγωνο,
resize σε WIDTH x HEIGHT, και τη γράφει ως raw binary (int32 ανά pixel)
ώστε να τη διαβάσει το host.cpp.

Χρήση: python3 prepare_input.py <input_image> [output.bin] [WIDTH] [HEIGHT]
"""
import sys
from PIL import Image
import numpy as np


def main():
    if len(sys.argv) < 2:
        print(f"Usage: {sys.argv[0]} <input_image> [output.bin] [WIDTH] [HEIGHT]")
        sys.exit(1)

    in_path = sys.argv[1]
    out_path = sys.argv[2] if len(sys.argv) > 2 else "input.bin"
    width = int(sys.argv[3]) if len(sys.argv) > 3 else 512
    height = int(sys.argv[4]) if len(sys.argv) > 4 else 512

    img = Image.open(in_path).convert("L")  # grayscale
    w, h = img.size

    # center crop σε τετράγωνο
    side = min(w, h)
    left = (w - side) // 2
    top = (h - side) // 2
    cropped = img.crop((left, top, left + side, top + side))

    # resize στο ζητούμενο μέγεθος (downscale -> χωρίς artifacts)
    resized = cropped.resize((width, height), Image.LANCZOS)
    resized.save("input_preview.png")  # για οπτικό έλεγχο πριν το stretch

    arr = np.array(resized).astype(np.int32)
    arr.tofile(out_path)

    print(f"OK: {in_path} ({w}x{h}) -> {out_path} ({width}x{height}, {arr.size} int32 τιμές)")
    print(f"Preview: input_preview.png | εύρος τιμών: {arr.min()}-{arr.max()}")


if __name__ == "__main__":
    main()
