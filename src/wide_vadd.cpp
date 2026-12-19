#include <ap_int.h>
#include <hls_stream.h>

typedef ap_uint<512> uint512_dt;
typedef hls::stream<uint512_dt> word_stream_t;   // 512-bit λέξεις, 16 pixels ανά στοιχείο

#ifndef HEIGHT
#define HEIGHT 512
#endif
#ifndef WIDTH
#define WIDTH  512
#endif
#define PIXELS_PER_WORD 16
#define WORDS_PER_ROW  (WIDTH / PIXELS_PER_WORD)   // π.χ. 512/16 = 32

// --- Στάδιο 1: μόνο διάβασμα 512-bit λέξεων από τη μνήμη -> stream (χωρίς unpack) ---
void read_input(const uint512_dt *in1, word_stream_t &w_out) {
    read_rows:
    for (int i = 0; i < HEIGHT; i++) {
        read_line:
        for (int w = 0; w < WORDS_PER_ROW; w++) {
            #pragma HLS PIPELINE II=1
            w_out.write(in1[i * WORDS_PER_ROW + w]);
        }
    }
}

// --- Στάδιο 2: συγχωνευμένα περάσματα unpack+min/max και stretch+pack ---
void compute_stretch(word_stream_t &w_in, word_stream_t &w_out) {
    compute_rows:
    for (int i = 0; i < HEIGHT; i++) {

        int local_A[WIDTH];
        #pragma HLS ARRAY_PARTITION variable=local_A cyclic factor=16

        int mini = 255, maxi = 0;

        unpack_minmax:
        for (int w = 0; w < WORDS_PER_ROW; w++) {
            #pragma HLS PIPELINE II=1
            uint512_dt word = w_in.read();
            int wmin = 255, wmax = 0;
            unpack:
            for (int p = 0; p < PIXELS_PER_WORD; p++) {
                #pragma HLS UNROLL
                int v = word.range(32 * p + 31, 32 * p);
                local_A[w * PIXELS_PER_WORD + p] = v;
                if (v < wmin) wmin = v;
                if (v > wmax) wmax = v;
            }
            if (wmin < mini) mini = wmin;
            if (wmax > maxi) maxi = wmax;
        }

        int Ri = maxi - mini;
        unsigned int Si = (Ri == 0) ? 0 : (255 * 65536) / Ri;

        stretch_pack:
        for (int w = 0; w < WORDS_PER_ROW; w++) {
            #pragma HLS PIPELINE II=1
            uint512_dt word;
            pack:
            for (int p = 0; p < PIXELS_PER_WORD; p++) {
                #pragma HLS UNROLL
                int v = local_A[w * PIXELS_PER_WORD + p];
                int out = (Ri == 0) ? v : (int)(((v - mini) * Si + 32768) >> 16);
                word.range(32 * p + 31, 32 * p) = out;
            }
            w_out.write(word);
        }
    }
}

// --- Στάδιο 3: μόνο γράψιμο 512-bit λέξεων από το stream -> μνήμη ---
void write_output(word_stream_t &w_in, uint512_dt *C) {
    write_rows:
    for (int i = 0; i < HEIGHT; i++) {
        write_line:
        for (int w = 0; w < WORDS_PER_ROW; w++) {
            #pragma HLS PIPELINE II=1
            C[i * WORDS_PER_ROW + w] = w_in.read();
        }
    }
}

extern "C" {
void vadd(const uint512_dt *in1, uint512_dt *C) {
    #pragma HLS INTERFACE m_axi port = in1 offset = slave bundle = gmem0
    #pragma HLS INTERFACE m_axi port = C offset = slave bundle = gmem1
    #pragma HLS INTERFACE s_axilite port = in1 bundle = control
    #pragma HLS INTERFACE s_axilite port = C bundle = control
    #pragma HLS INTERFACE s_axilite port = return bundle = control

    #pragma HLS DATAFLOW

    word_stream_t stream_a;
    word_stream_t stream_b;
    #pragma HLS STREAM variable=stream_a depth=8
    #pragma HLS STREAM variable=stream_b depth=8

    read_input(in1, stream_a);
    compute_stretch(stream_a, stream_b);
    write_output(stream_b, C);
}
}
