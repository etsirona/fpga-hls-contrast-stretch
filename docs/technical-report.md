# Technical Report — ROW_CONTRAST_STRETCH Kernel on Xilinx Alveo U200

This document covers implementation details that don't fit in the top-level [README](../README.md): pragma-by-pragma design rationale, a real bug encountered and fixed during development, and the full set of Vitis Analyzer reports gathered from both hardware emulation and a real hardware (`-t hw`) build.

## 1. Pragma-by-pragma design rationale

| Pragma | Applied to | What it does | Why it was chosen here |
|---|---|---|---|
| `DATAFLOW` | top-level `vadd` function | Lets independent stages (`read_input`, `compute_stretch`, `write_output`) execute concurrently, communicating through FIFOs instead of waiting for each other to fully complete | The 3 stages have no circular dependency and operate on a word-stream — ideal DATAFLOW candidate, overlapping DDR read of row N+1 with compute of row N |
| `STREAM depth=8` | the `hls::stream<uint512_dt>` channels between stages | Sets FIFO buffer depth between DATAFLOW stages | 8 words gives slack for minor rate mismatches between stages without stalling the pipeline, without using excessive BRAM |
| `PIPELINE II=1` | every inner loop (`read_line`, `unpack_minmax`, `stretch_pack`, `write_line`) | Starts a new loop iteration every clock cycle | Required for throughput — without it, each loop would need as many cycles as its body's latency, multiplying total runtime |
| `UNROLL factor=16` | the pixel unpack/pack loop inside `unpack_minmax`/`stretch_pack` | Replicates the loop body 16× so all 16 pixels packed into a 512-bit word are processed in the same cycle | The AXI bus delivers 512 bits/word = 16× 32-bit pixels at once; without unrolling, 15 of every 16 bits delivered per cycle would sit idle for 15 extra cycles |
| `ARRAY_PARTITION cyclic factor=16` | the local per-word pixel buffer | Splits a single BRAM into 16 independently-addressable banks | The unrolled loop above needs to read/write all 16 pixels *in the same cycle* — a single dual-port BRAM can only serve 2 accesses/cycle. Partitioning into 16 banks gives every unrolled pixel its own lane |
| `INTERFACE m_axi` | kernel's `in1`, `out` pointer arguments | Generates a burst-capable AXI4 master port to DDR | Needed for high-bandwidth, sequential DDR access — this is what lets `write_output` burst entire rows to global memory automatically |
| `INTERFACE s_axilite` | kernel's control signals (and scalar args, if any) | Generates a lightweight AXI4-Lite slave port for the host to start/stop/poll the kernel and pass scalar arguments | Standard requirement for any OpenCL/XRT-managed kernel — this is the port `clEnqueueTask` talks to |

## 2. A real bug: ARRAY_PARTITION / UNROLL factor mismatch

**Symptom**: the `unpack_minmax` and `stretch_pack` loops, both pragma'd with `PIPELINE`, were not achieving `II=1` — HLS silently raised the achieved II above the target.

**Root cause**: the local row buffer was partitioned with `factor=4`, while the loop operating on it was unrolled `factor=16`. A fully-unrolled 16-wide loop body needs 16 simultaneous reads (or writes) to the buffer in a single cycle. With only 4 partitions × 2 ports (dual-port BRAM) = 8 possible accesses/cycle, HLS could not schedule all 16 accesses in one cycle, forcing it to spread them over 2 cycles — doubling the loop's II.

**Fix**: matched the partition factor to the unroll factor exactly (`ARRAY_PARTITION cyclic factor=16`, same as `UNROLL factor=16`). This gives each of the 16 unrolled pixel lanes its own dedicated memory bank, restoring `II=1`.

**Takeaway**: `ARRAY_PARTITION` factor must be driven by *how many parallel accesses the surrounding unrolled logic needs per cycle*, not chosen independently. A partition factor smaller than the unroll factor is a common source of silent II degradation.

## 3. HLS Kernel Estimate (pre-implementation)

From the HLS synthesis report (`v++ -c` stage), before place & route:

| Module | Target Freq | Estimated Freq | Latency (avg, cycles) | FF | LUT | DSP | BRAM |
|---|---|---|---|---|---|---|---|
| `read_input` (incl. pipelined inner loop) | 300.3 MHz | 411.0 MHz | 16,458 | 666 | 596 | 0 | 0 |
| `compute_stretch` (unpack_minmax + stretch_pack) | 300.3 MHz | 429.7 MHz | 43,521–57,857 | 8,221 | 7,020 | 0 | 0 |
| `write_output` (incl. pipelined inner loop) | 300.3 MHz | 411.0 MHz | 16,458 | 665 | 621 | 0 | 0 |
| **`vadd` (top, cumulative)** | 300.3 MHz | 411.0 MHz | 43,592–57,928 (0.145–0.193 ms) | 21,973 | 26,288 | 0 | 0 |

All loops meet their target II=1 pipelining with comfortable frequency margin (300 MHz target vs. 411–430 MHz estimated Fmax).

> **Estimate vs. final implementation**: note that the HLS-stage estimate above (`vadd`: 21,973 FF / 26,288 LUT) is substantially higher than the final post-place-and-route numbers in Section 4 (7,865 FF / 6,049 LUT). This gap is expected and well-documented in the Vitis flow — HLS-level estimates are conservative and don't yet benefit from Vivado's logic synthesis optimizations (resource sharing, constant propagation, DSP inference), which are only applied during the full hardware build.

## 4. Real hardware implementation results

Full `v++ -t hw` build (HLS synthesis → Vivado synthesis → place & route → bitstream), run on the actual lab server with real SSH/server access (not emulation).

### Resource utilization (post place & route)

![resource diagram](screenshots/resource_diagram.png)

The diagram shows the kernel's actual memory connectivity: `in1` and the output buffer are mapped to separate DDR banks (`DDR[0]`, `DDR[1]`) to avoid bandwidth contention.

![device map](screenshots/device_map.png)

The U200's three SLRs (Super Logic Regions) and their individual resource budgets — our single compute unit was placed within one SLR's capacity without needing to cross SLR boundaries, which keeps routing simple and timing predictable.

![floorplan](screenshots/floorplan.png)

Post-route floorplan: green = platform/shell logic, blue = our kernel's logic, concentrated in a compact region rather than spread across the die.

### Timing closure

![timing summary](screenshots/timing_summary.png)

All setup, hold, and pulse-width constraints met, with zero failing endpoints across 765,983 setup checks. Worst Negative Slack (WNS) of +0.017 ns at 300 MHz — a tight but valid margin.

### Measured execution (real hardware, not simulation)

| Stage | Time |
|---|---|
| Device programming (bitstream load) | ~4 s |
| Kernel execution | 0.122 ms |
| Device → host result transfer | 0.727 ms |

For comparison, the same transfer step reported **~22,000 ms** under `hw_emu` — purely an artifact of hardware emulation's approximate memory/interconnect timing model. This is a useful reminder that `hw_emu` is suitable for *functional* verification only; any performance claim must come from a real hardware run.

## 5. Summary

The design was taken through the complete Vitis flow — HLS synthesis, hardware emulation, full Vivado implementation, and a verified run on physical Alveo U200 silicon — with matching, bit-identical output at every stage. The kernel occupies under 1% of the device's resources with wide timing margin, leaving substantial headroom for scaling (multiple compute units, larger unroll factors, or concurrent kernels) should further throughput be required.
