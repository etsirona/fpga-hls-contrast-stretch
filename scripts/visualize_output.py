#!/usr/bin/env python3
"""
Διαβάζει το raw binary αποτέλεσμα (int32 ανά pixel) που έγραψε το host.cpp
και το μετατρέπει σε PNG, μαζί με side-by-side before/after preview.

Χρήση: python3 visualize_output.py [output.bin] [WIDTH] [HEIGHT] [input_preview.png]
"""
import sys
from PIL import Image
import numpy as np


def main():
    out_path = sys.argv[1] if len(sys.argv) > 1 else "output.bin"
    width = int(sys.argv[2]) if len(sys.argv) > 2 else 512
    height = int(sys.argv[3]) if len(sys.argv) > 3 else 512
    input_preview = sys.argv[4] if len(sys.argv) > 4 else "input_preview.png"

    arr = np.fromfile(out_path, dtype=np.int32).reshape(height, width)
    arr = np.clip(arr, 0, 255).astype(np.uint8)

    out_img = Image.fromarray(arr)
    out_img.save("output_preview.png")
    print(f"OK: {out_path} -> output_preview.png | εύρος τιμών: {arr.min()}-{arr.max()}")

    try:
        in_img = Image.open(input_preview).convert("L")
        combined = Image.new("L", (width * 2 + 20, height), color=255)
        combined.paste(in_img, (0, 0))
        combined.paste(out_img, (width + 20, 0))
        combined.save("before_after.png")
        print("Saved before_after.png (side-by-side)")
    except FileNotFoundError:
        print(f"({input_preview} not found — skipping side-by-side)")


if __name__ == "__main__":
    main()
