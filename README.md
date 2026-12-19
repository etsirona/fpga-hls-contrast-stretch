# Row-Wise Contrast Stretch on FPGA (Xilinx Alveo U200)

A hardware-accelerated image contrast-stretch kernel, written in Vitis HLS and deployed on a real Xilinx Alveo U200 accelerator card. Built as part of an ECE course lab (Hardware/Software Co-Design), then extended into a complete, self-contained project: parametrized kernel, real-image I/O pipeline, and verified results on both simulation and real hardware.

## What it does

The kernel performs a **row-wise min-max contrast stretch** on a grayscale image: for every row, it finds the minimum and maximum pixel value, then remaps that row's pixels linearly to the full 0–255 range.

```
output[i][j] = (input[i][j] - min_i) * 255 / (max_i - min_i)
```

This is applied **per row independently** — an architectural choice that enables a fully pipelined, streaming hardware design, at the cost of a visible artifact on low-contrast images (see [Results](#results)).

## Architecture

The kernel is a 3-stage `DATAFLOW` pipeline operating on 512-bit wide words (16 pixels/word) to exploit the full memory bus width:

```
read_input → compute_stretch → write_output
  (DDR→stream)   (unpack, min/max,      (stream→DDR)
                  stretch, pack)
```

| Pragma | Where | Purpose |
|---|---|---|
| `DATAFLOW` | top-level `vadd` | Overlaps the 3 stages in a streaming pipeline |
| `STREAM depth=8` | inter-stage `hls::stream` | FIFO buffering between stages |
| `PIPELINE II=1` | all inner loops | One iteration issued per clock cycle |
| `UNROLL factor=16` | pixel unpack/pack loop | Processes all 16 pixels of a 512-bit word in parallel |
| `ARRAY_PARTITION cyclic factor=16` | local row buffer | Matches the UNROLL factor — gives the unrolled loop conflict-free parallel access |
| `INTERFACE m_axi` / `s_axilite` | kernel ports | AXI burst access to DDR + control/status registers |

**Image size** is parametrized via `#ifndef HEIGHT/WIDTH` (default 512×512), overridable at compile time with `-DHEIGHT=... -DWIDTH=...`, as long as `WIDTH` is a multiple of 16.

### A bug worth documenting

An early version used `ARRAY_PARTITION factor=4` while the unpack/pack loop was unrolled by 16× — the local buffer couldn't serve 16 parallel accesses per cycle with only 4 partitions × 2 ports, forcing HLS to silently raise the loop's II above 1. Matching the partition factor to the unroll factor (both = 16) restored `II=1` across all pipelined loops.

## Results

### Functional verification
- **Hardware emulation (`hw_emu`)**: `TEST PASSED`
- **Real hardware (`-t hw`, Alveo U200)**: `TEST PASSED`, bit-identical output to simulation

### Visual demonstration

A real low-light photograph ([source](https://unsplash.com), free-to-use license), cropped/resized to 512×512, run through the actual deployed kernel:

![before/after](assets/before_after.png)

The horizontal banding in the output is **expected, not a bug** — it's the direct visual signature of row-wise (rather than global) contrast stretch on a noisy, low-dynamic-range image: each row's sensor noise gets independently stretched to the full range.

### Resource utilization (post place & route, real hardware)

![utilization](assets/utilization_chart.png)

| Resource | Used | Available | Utilization |
|---|---|---|---|
| LUT | 6,049 | 989,125 | 0.61% |
| Register | 7,865 | 2,089,536 | 0.38% |
| BRAM | 15 | 1,874 | 0.80% |
| URAM | 0 | 940 | 0% |
| DSP | 32 | 6,830 | 0.47% |

The kernel's footprint is tiny relative to the device — substantial headroom remains for multiple compute units, larger unroll factors, or additional concurrent kernels.

### Timing

- **Estimated Fmax**: 411–430 MHz across all pipeline stages (target: 300 MHz)
- **Timing closure (real implementation)**: all constraints met — WNS +0.017 ns, 0 failing endpoints out of 765,983
- **Measured kernel execution (real hardware)**: 0.122 ms
- **Measured device-to-host transfer (real hardware)**: 0.727 ms

*(For reference: `hw_emu` reported ~22,000 ms for the same transfer — an artifact of its approximate memory-interconnect model, not a real number. Always validate timing claims against real hardware.)*

### Power & thermal (real hardware, idle/baseline)

| Metric | Value |
|---|---|
| Board power | 42.3 W / 75 W max |
| FPGA die temperature | 42 °C |

Given the kernel's sub-millisecond runtime and <1% resource footprint, its incremental contribution to power draw is not resolvable with point-in-time sensor sampling — these numbers represent the board's baseline with the bitstream loaded.

## Repository structure

```
.
├── src/
│   ├── wide_vadd.cpp     # HLS kernel
│   ├── host.cpp          # OpenCL/XRT host application
│   ├── xcl2.hpp / xcl2.cpp   # Xilinx OpenCL helper library (from Vitis_Accel_Examples)
│   └── event_timer.hpp / event_timer.cpp   # lightweight host-side timing utility
├── scripts/
│   ├── prepare_input.py  # image → raw binary (host input)
│   └── visualize_output.py # raw binary → PNG (before/after)
├── assets/                # charts, sample images
└── docs/
    ├── technical-report.md
    └── screenshots/       # Vitis Analyzer reports (utilization, timing, floorplan)
```

## Running it

Requires Vitis 2022.2 and the `xilinx_u200_gen3x16_xdma_2_202110_1` platform installed.

```bash
# 1. Prepare an input image (any size/format — center-cropped and resized)
python3 scripts/prepare_input.py photo.jpg input.bin 512 512

# 2. Build the kernel (HLS synthesis → .xo)
v++ -c -t hw_emu --platform xilinx_u200_gen3x16_xdma_2_202110_1 \
    -k vadd -o build/vadd.xo src/wide_vadd.cpp

# 3. Link the kernel with the platform (→ .xclbin). Swap -t hw_emu for -t hw
#    to target real hardware instead of emulation (takes hours, not minutes).
v++ -l -t hw_emu --platform xilinx_u200_gen3x16_xdma_2_202110_1 \
    -o build/binary_container_1.xclbin build/vadd.xo

# 4. Build the host application
g++ -std=c++17 -I$XILINX_XRT/include -L$XILINX_XRT/lib \
    src/host.cpp src/xcl2.cpp src/event_timer.cpp -lOpenCL -lxrt_coreutil -o host

# 5. Run (binary_container_1.xclbin is the 1st arg, input.bin is optional)
./host build/binary_container_1.xclbin input.bin

# 6. Visualize the result
python3 scripts/visualize_output.py output.bin 512 512 input_preview.png
```

## What this demonstrates

- Writing and optimizing HLS kernels with pipelining, loop unrolling, array partitioning, and dataflow streaming
- Diagnosing and fixing a real II-violation bug caused by an unroll/partition factor mismatch
- End-to-end OpenCL/XRT host development, independent of any image library (raw binary interchange, kept the host minimal and focused)
- Taking a design from HLS synthesis through full place-and-route to a verified run on physical hardware — not just simulation
- Reading and interpreting Vitis Analyzer reports: resource utilization, timing closure, and kernel-level latency/frequency estimates

## Future work

Resource utilization is under 1% across the board (see [Results](#results)), so the design has significant headroom left unused. The most direct way to use it: process **multiple 512-bit words per cycle** instead of one, by widening the `m_axi` interface (additional AXI ports / wider burst) and scaling `ARRAY_PARTITION` to match — the same unroll-matches-partition principle documented above, applied one level higher. Current throughput is memory-bandwidth-bound, not compute-bound, so this is the lever that would actually move performance.

## Acknowledgments & license

`src/xcl2.hpp`/`xcl2.cpp` are adapted from AMD/Xilinx's [Vitis_Accel_Examples](https://github.com/Xilinx/Vitis_Accel_Examples) (Apache-2.0), used here as the standard OpenCL/XRT host helper library.

This project (excluding the above) is licensed under the [MIT License](LICENSE).
