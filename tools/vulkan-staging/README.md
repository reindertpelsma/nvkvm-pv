# Vulkan staging for Linux guests

FFmpeg can import a frame directly from a process heap. The guest driver
cannot safely convert a whole heap mapping for one frame. This explicit
Vulkan layer omits `VK_EXT_external_memory_host` from the list of available
device extensions. FFmpeg then copies frames through staging buffers.
The Vulkan filter still runs on the GPU. The extra copies can cost throughput.

Build inside the guest from the repository root with Vulkan development
headers, a C compiler and pthreads. Keep the library next to its manifest.

```sh
cd tools/vulkan-staging
cc -O2 -Wall -Wextra -fPIC -shared -pthread staging.c -o libnvkvm_staging.so
VK_LAYER_PATH="$PWD" bash ../../tests/repro/vulkan_staging.sh
```

For a single application, set both variables on that command.

```sh
VK_LAYER_PATH="$PWD" VK_INSTANCE_LAYERS=VK_LAYER_NVKVM_staging ffmpeg -v verbose -init_hw_device vulkan=gpu:0 -filter_hw_device gpu -f lavfi -i testsrc2=size=640x360:rate=30 -vf hwupload,hflip_vulkan,hwdownload,format=yuv420p -frames:v 30 -f md5 -
```

Omit the variables to restore normal enumeration. The layer cannot add a
copy path to an application that requires external host memory. The reference
checksum uses FFmpeg 7.1.6 and NVIDIA 595.91.07 on an RTX 3080.
