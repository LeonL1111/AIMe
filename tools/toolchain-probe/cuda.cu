#include <cuda_runtime.h>

__global__ void aimeToolchainProbeKernel(int *value) {
    if (threadIdx.x == 0)
        *value = 1;
}
