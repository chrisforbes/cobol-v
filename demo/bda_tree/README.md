# Buffer Device Address Tree Demo, in COBOL-V

A headless Vulkan 1.2 compute demo that performs parallel pointer-chasing
lookups over a shuffled 1,023-node Binary Search Tree using **zero descriptor
sets** — all buffer addresses (`ROOT-PTR`, `QUERIES-PTR`, `RESULTS-PTR`) are
passed via push constants (`VK_KHR_buffer_device_address`).

Each shader invocation:
1. Reads its query key from an unbounded `BASED` array (`OCCURS UNBOUNDED TIMES`).
2. Walks the shuffled BST by chasing self-referential 64-bit `LEFT-CHILD` and
   `RIGHT-CHILD` pointers (`SET ADDRESS OF TREE-NODE TO ...`).
3. Atomically increments `VISIT-COUNT OF TREE-NODE` (`ATOMIC-ADD` on
   `PhysicalStorageBuffer`) at every visited node.
4. Writes the lookup result and traversal depth to `RESULT-REC(IDX)`.

The host runner verifies all 16,384 query results, traversal depths, and all
1,023 per-node atomic visit counts against a CPU reference traversal.

## Running

```sh
build/Debug/bda_tree_runner build/bda_tree/tree_search.spv
```
