# Parallel List Ranking (Pointer Jumping) Demo, in COBOL-V

A headless Vulkan 1.2 compute demo implementing **Wyllie's parallel list ranking**
algorithm using ISO COBOL 2002 `IS TYPEDEF` / `TYPE` and Buffer Device Address
(`VK_KHR_buffer_device_address`) with **zero descriptor sets**.

The shader declares one reusable `LIST-NODE-T IS TYPEDEF` layout and **four
simultaneous `BASED` windows** (`CURR-NODE`, `NEXT-NODE`, `JUMP-NODE`, `DST-NODE`)
all sharing the same SPIR-V `PhysicalStorageBuffer` struct type. Across
`ceil(log2(4096)) = 12` ping-pong dispatches, every node in a randomly shuffled
4,096-node linked list computes its exact distance to the tail.

## Running

```sh
build/Debug/bda_list_rank_runner build/bda_list_rank/list_rank.spv
```
