#!/bin/bash
# ABOUTME: Verify Vulkan upload, filter and download through staging buffers.
# ABOUTME: Check both the FFmpeg exit status and a direct RTX 3080 reference.
set -eu
: "${VK_LAYER_PATH:?Set VK_LAYER_PATH to the built Vulkan staging directory}"
export VK_INSTANCE_LAYERS=VK_LAYER_NVKVM_staging
output=$(timeout -k 3 60 ffmpeg -v error -init_hw_device vulkan=gpu:0 \
    -filter_hw_device gpu -f lavfi -i testsrc2=size=640x360:rate=30 \
    -vf hwupload,hflip_vulkan,hwdownload,format=yuv420p -frames:v 30 -f md5 -)
printf '%s\n' "$output"
test "$output" = "MD5=484a703b1cf2f4c20efad50b143ab280"
