// ABOUTME: Compile and run an integer kernel on an OpenCL GPU.
// ABOUTME: Check every output word against a CPU calculation.
#define CL_TARGET_OPENCL_VERSION 120
#include <CL/cl.h>
#include <stdio.h>
#include <stdlib.h>

#define CHECK(call) do { cl_int rc = (call); if (rc != CL_SUCCESS) { \
    fprintf(stderr, "%s failed (%d)\n", #call, rc); return 1; } } while (0)

int main(void)
{
    enum { N = 65536 };
    static cl_uint values[N];
    cl_platform_id platform;
    cl_device_id device;
    char name[256];
    cl_int err;
    CHECK(clGetPlatformIDs(1, &platform, NULL));
    CHECK(clGetDeviceIDs(platform, CL_DEVICE_TYPE_GPU, 1, &device, NULL));
    CHECK(clGetDeviceInfo(device, CL_DEVICE_NAME, sizeof(name), name, NULL));
    printf("OpenCL GPU %s\n", name);
    cl_context ctx = clCreateContext(NULL, 1, &device, NULL, NULL, &err);
    CHECK(err);
    cl_command_queue q = clCreateCommandQueue(ctx, device, 0, &err);
    CHECK(err);
    const char *src = "__kernel void transform(__global uint *x) {"
                      "uint i=get_global_id(0); x[i]=x[i]*17u+i; }";
    cl_program program = clCreateProgramWithSource(ctx, 1, &src, NULL, &err);
    CHECK(err);
    CHECK(clBuildProgram(program, 1, &device, NULL, NULL, NULL));
    cl_kernel kernel = clCreateKernel(program, "transform", &err);
    CHECK(err);
    for (cl_uint i = 0; i < N; ++i)
        values[i] = i ^ 0x51a7u;
    cl_mem buf = clCreateBuffer(ctx, CL_MEM_READ_WRITE | CL_MEM_COPY_HOST_PTR,
                                sizeof(values), values, &err);
    CHECK(err);
    CHECK(clSetKernelArg(kernel, 0, sizeof(buf), &buf));
    size_t count = N;
    CHECK(clEnqueueNDRangeKernel(q, kernel, 1, NULL, &count, NULL, 0, NULL, NULL));
    CHECK(clEnqueueReadBuffer(q, buf, CL_TRUE, 0, sizeof(values), values, 0, NULL, NULL));
    for (cl_uint i = 0; i < N; ++i) {
        if (values[i] != (i ^ 0x51a7u) * 17u + i) {
            fprintf(stderr, "Mismatch at %u\n", i);
            return 1;
        }
    }
    CHECK(clReleaseMemObject(buf));
    CHECK(clReleaseKernel(kernel));
    CHECK(clReleaseProgram(program));
    CHECK(clReleaseCommandQueue(q));
    CHECK(clReleaseContext(ctx));
    puts("PASS OpenCL 65536 words verified");
    return 0;
}
