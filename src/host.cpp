#include "xcl2.hpp"
#include "event_timer.hpp"
#include <algorithm>
#include <vector>
#include <cstdio>
#include <cstdlib>
#include <string>

#ifndef HEIGHT
#define HEIGHT 512
#endif
#ifndef WIDTH
#define WIDTH  512
#endif

// Διαβάζει DATA_SIZE int32 τιμές από raw binary αρχείο (φτιαγμένο από το
// prepare_input.py). Επιστρέφει false αν το αρχείο δεν υπάρχει/δεν ταιριάζει.
static bool load_raw_input(const std::string &path,
                            std::vector<int, aligned_allocator<int>> &out) {
  FILE *f = fopen(path.c_str(), "rb");
  if (!f) {
    std::cout << "Δεν βρέθηκε το αρχείο εισόδου: " << path << std::endl;
    return false;
  }
  size_t read_count = fread(out.data(), sizeof(int), out.size(), f);
  fclose(f);
  if (read_count != out.size()) {
    std::cout << "Λάθος μέγεθος στο " << path << " (περίμενα "
              << out.size() << " int, βρήκα " << read_count << ")" << std::endl;
    return false;
  }
  std::cout << "Φορτώθηκε πραγματική εικόνα από: " << path << std::endl;
  return true;
}

int main(int argc, char **argv) {
  if (argc < 2) {
    std::cout << "Usage: " << argv[0] << " <XCLBIN File> [input.bin]" << std::endl;
    return EXIT_FAILURE;
  }

  EventTimer et;
  std::string binaryFile = argv[1];

  const int DATA_SIZE = HEIGHT * WIDTH;
  size_t vector_size_bytes = sizeof(int) * DATA_SIZE;

  cl_int err;
  cl::Context context;
  cl::Kernel krnl_vadd;
  cl::CommandQueue q;

  // Allocate Memory in Host Memory
  et.add("Allocate Memory in Host Memory");
  std::vector<int, aligned_allocator<int>> host_A(DATA_SIZE);
  std::vector<int, aligned_allocator<int>> host_C(DATA_SIZE);
  std::vector<int, aligned_allocator<int>> source_sw_results(DATA_SIZE);
  et.finish();

  // Fill test data (πραγματική εικόνα αν δοθεί, αλλιώς τυχαία)
  et.add("Fill the buffers and compute Software Verification");
  bool using_real_image = false;
  if (argc >= 3) {
      using_real_image = load_raw_input(argv[2], host_A);
  }
  if (!using_real_image) {
      for (int i = 0; i < DATA_SIZE; i++) host_A[i] = rand() % 256;
  }
  for (int i = 0; i < DATA_SIZE; i++) host_C[i] = 0;

  // Software reference - ίδιος αλγόριθμος ROW_CONTRAST_STRETCH
  for (int i = 0; i < HEIGHT; i++) {
      int mini = 255;
      int maxi = 0;
      for (int j = 0; j < WIDTH; j++) {
          if (mini > host_A[i * WIDTH + j]) mini = host_A[i * WIDTH + j];
          if (maxi < host_A[i * WIDTH + j]) maxi = host_A[i * WIDTH + j];
      }
      int Ri = maxi - mini;
      if (Ri == 0) {
          for (int j = 0; j < WIDTH; j++) {
              source_sw_results[i * WIDTH + j] = host_A[i * WIDTH + j];
          }
      } else {
          unsigned int Si = (255 * 65536) / Ri;
          for (int j = 0; j < WIDTH; j++) {
              source_sw_results[i * WIDTH + j] = ((host_A[i * WIDTH + j] - mini) * Si + 32768) >> 16;
          }
      }
  }
  et.finish();

  // OPENCL HOST CODE AREA START
  auto devices = xcl::get_xil_devices();
  et.add("Load Binary File to Alveo U200");
  auto fileBuf = xcl::read_binary_file(binaryFile);
  cl::Program::Binaries bins{{fileBuf.data(), fileBuf.size()}};
  int valid_device = 0;
  for (unsigned int i = 0; i < devices.size(); i++) {
    auto device = devices[i];
    OCL_CHECK(err, context = cl::Context(device, NULL, NULL, NULL, &err));
    OCL_CHECK(err, q = cl::CommandQueue(context, device, CL_QUEUE_PROFILING_ENABLE, &err));
    std::cout << "Trying to program device[" << i << "]: " << device.getInfo<CL_DEVICE_NAME>() << std::endl;
    cl::Program program(context, {device}, bins, NULL, &err);
    if (err != CL_SUCCESS) {
      std::cout << "Failed to program device[" << i << "] with xclbin file!\n";
    } else {
      std::cout << "Device[" << i << "]: program successful!\n";
      OCL_CHECK(err, krnl_vadd = cl::Kernel(program, "vadd", &err));
      valid_device++;
      break;
    }
  }
  if (valid_device == 0) {
    std::cout << "Failed to program any device found, exit!\n";
    exit(EXIT_FAILURE);
  }
  et.finish();

  // Allocate Buffer in Global Memory — μόνο A (in1) και C (out), όχι in2
  et.add("Allocate Buffer in Global Memory");
  OCL_CHECK(err, cl::Buffer buffer_A(context, CL_MEM_USE_HOST_PTR | CL_MEM_READ_ONLY,
                                     vector_size_bytes, host_A.data(), &err));
  OCL_CHECK(err, cl::Buffer buffer_C(context, CL_MEM_USE_HOST_PTR | CL_MEM_WRITE_ONLY,
                                     vector_size_bytes, host_C.data(), &err));
  et.finish();

  et.add("Set the Kernel Arguments");
  OCL_CHECK(err, err = krnl_vadd.setArg(0, buffer_A));
  OCL_CHECK(err, err = krnl_vadd.setArg(1, buffer_C));
  et.finish();

  et.add("Copy input data to device global memory");
  OCL_CHECK(err, err = q.enqueueMigrateMemObjects({buffer_A}, 0));
  et.finish();

  et.add("Launch the Kernel");
  OCL_CHECK(err, err = q.enqueueTask(krnl_vadd));
  et.finish();

  et.add("Copy Result from Device Global Memory to Host Local Memory");
  OCL_CHECK(err, err = q.enqueueMigrateMemObjects({buffer_C}, CL_MIGRATE_MEM_OBJECT_HOST));
  OCL_CHECK(err, err = q.finish());
  et.finish();
  // OPENCL HOST CODE AREA END

  et.add("Compare the results of the Device to the simulation");
  bool match = true;
  for (int i = 0; i < DATA_SIZE; i++) {
    if (host_C[i] != source_sw_results[i]) {
      std::cout << "Error: Result mismatch at pixel " << i << std::endl;
      std::cout << "CPU result = " << source_sw_results[i]
                << " | FPGA result = " << host_C[i] << std::endl;
      match = false;
      break;
    }
  }
  et.finish();

  // Αν δουλέψαμε με πραγματική εικόνα, σώσε το αποτέλεσμα σε raw binary
  // ώστε το visualize_output.py να το μετατρέψει σε PNG
  if (using_real_image) {
    FILE *fout = fopen("output.bin", "wb");
    if (fout) {
      fwrite(host_C.data(), sizeof(int), host_C.size(), fout);
      fclose(fout);
      std::cout << "Saved output.bin (" << DATA_SIZE << " int32 values)" << std::endl;
    }
  }

  std::cout << "----------------- Key execution times -----------------" << std::endl;
  et.print();
  std::cout << "TEST " << (match ? "PASSED" : "FAILED") << std::endl;
  return (match ? EXIT_SUCCESS : EXIT_FAILURE);
}
