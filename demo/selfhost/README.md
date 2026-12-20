# Self-Hosted COBOL-V Compiler (Running on the GPU)

A self-hosting COBOL-V compiler written in COBOL-V (`cobolv_self.cob`) that runs
as a Vulkan 1.2 compute shader using Buffer Device Address (`VK_KHR_buffer_device_address`)
with zero descriptor sets.

## Bootstrap Fixed-Point Test

1. **Stage 0 (Host C++)**: `cobolv` compiles `demo/selfhost/cobolv_self.cob` → `build/selfhost/stage1.spv`.
2. **Stage 1 (GPU)**: `selfhost_runner` dispatches `stage1.spv` on `cobolv_self.cob` → `stage2.spv`.
3. **Stage 2 (GPU)**: `selfhost_runner` dispatches `stage2.spv` on `cobolv_self.cob` → `stage3.spv`.
4. **Fixed Point**: Verifies `stage2.spv == stage3.spv` bit-for-bit, and both pass `spirv-val`.

```sh
build/Debug/selfhost_runner --bootstrap build/selfhost/stage1.spv demo/selfhost/cobolv_self.cob build/selfhost
spirv-val --target-env vulkan1.1 build/selfhost/stage2.spv
spirv-val --target-env vulkan1.1 build/selfhost/stage3.spv
```
