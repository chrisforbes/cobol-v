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
spirv-val --target-env vulkan1.2 build/selfhost/stage2.spv
spirv-val --target-env vulkan1.2 build/selfhost/stage3.spv
```

You can also compile any standalone COBOL-V Core shader on the GPU:

```sh
build/Debug/selfhost_runner build/selfhost/stage1.spv <input.cob> <output.spv>
```

---

## "COBOL-V Core" Subset & Restrictions

`cobolv_self.cob` implements **COBOL-V Core**, the bootstrap subset required to
compile itself into valid SPIR-V 1.3. It is intentionally smaller than the full
C++ `cobolv` compiler.

### Supported
- **Shader stage**: `VULKAN-COMPUTE-SHADER` (`LOCAL-SIZE IS (X, Y, Z)`).
- **Resources & Data**:
  - `ACCESS-PUSH` push constant block (`FILE SECTION` / `FD`).
  - `LINKAGE SECTION` standalone `01 <name> BASED.` records (always `STD430` layout) with `05` scalar, pointer, fixed-size array (`OCCURS N TIMES`), or trailing runtime-sized array (`OCCURS UNBOUNDED TIMES`) fields.
  - `WORKING-STORAGE SECTION` `01` items (`PIC U`, `PIC I`, `PIC B`, `USAGE IS POINTER TO <based-rec>`, optional `VALUE <int>`, optional `OCCURS N TIMES`).
- **Statements**:
  - `MOVE <expr> TO <lvalue>` and `COMPUTE <lvalue> = <expr>`
  - `SET ADDRESS OF <based-rec> TO <ptr-expr>`
  - `IF <cond> ... [ELSE ...] END-IF`
  - `EVALUATE <expr> WHEN <int> ... [WHEN OTHER ...] END-EVALUATE` (`OpSwitch`)
  - `PERFORM <paragraph>` (out-of-line `OpFunctionCall`) and `PERFORM UNTIL <cond> ... END-PERFORM`
  - `GOBACK`
- **Expressions**:
  - Integer literals (decimal), variables, `ARR(expr)`, `FIELD OF REC`, `ARR(expr) OF REC`
  - Arithmetic & bitwise: `+`, `-`, `*`, `/`, `MOD`, `BIT-AND`, `BIT-OR`, `BIT-XOR`, `BIT-NOT`, `BIT-LSHIFT`, `BIT-RSHIFT`, unary `-`
  - Comparisons & logic: `=`, `<>`, `<`, `>`, `<=`, `>=`, `AND`, `OR`, `NOT`
  - Parentheses `(...)` and `INT-TO-UINT(x)` / `UINT-TO-INT(x)`
- **Comments**: `*>` to end of line.

### Restrictions (Not Supported in COBOL-V Core)
- **No graphics stages or built-ins**: No `VULKAN-VERTEX-SHADER`, `VULKAN-FRAGMENT-SHADER`, `INPUT`/`OUTPUT SECTION`, `INTERPOLATE`, `DISCARD`, or `SPECIAL-NAMES` hardware built-ins (`GPU-GLOBAL-ID`, etc.).
- **No floating-point, vector, or matrix types**: No `PIC FLOAT`, `V(n)`, `IV(n)`, `UV(n)`, `BV(n)`, `M(r,c)`, float literals (`3.14`), swizzles, or `CALL` (GLSL.std.450 / derivatives).
- **No descriptor-set resources or GPU ops**: No `ACCESS-UNIFORM`, `ACCESS-STORAGE`, `LOCAL-STORAGE` (workgroup memory), images/textures/samplers (`READ`/`WRITE`/`INQUIRE`), `SYNC WORKGROUP`, `ATOMIC-*`, `CONSULT COHORT`, or `RAY-QUERY` / `ACCELERATION-STRUCTURE`.
- **Simplified BDA only**:
  - Only standalone `01 <name> BASED.` records with `STD430` layout (no `IS TYPEDEF`/`TYPE`, no `LAYOUT IS STD140|SCALAR`, no self-referential/forward pointers).
  - Only typed `USAGE IS POINTER TO <based-rec>` and `SET ADDRESS OF <rec> TO <expr>` (no untyped `USAGE IS POINTER`, no `POINTER-TO` casts, no `NULL`/`NULLS`, no pointer `=`/`<>`, no `ADDRESS OF`, no `UP BY`/`DOWN BY`, and no direct `FIELD OF REC(IDX)` record indexing).
- **Simplified control flow**: No `PERFORM VARYING` or `PERFORM N TIMES` (use `PERFORM UNTIL`).
- **No debug info (`-g`)** and **minimal error checking**: Assumes well-typed COBOL-V Core input; reports only basic lex/symbol/statement error codes and line numbers via `STATUS-REC`.
- **Reserved tokens**: `U`, `I`, `B`, and `OTHER` are lexed as keywords and cannot be used as variable names.
- **Fixed compile-time limits** (due to static GPU scratch/stack sizing):
  - Max 65,536 tokens (`TOK-BUF`)
  - Max 4,096 symbols, 4,096 cached constants, 4,096 cached pointer types (`SYM-BUF`)
  - Max 64 fields per struct, 65,536 words per SPIR-V stream slice (`cap`/`anno`/`type`/`body`), 262,144 total output words
  - Max expression stack depth 64, control-flow nesting depth 32, and 256 active `EVALUATE` `WHEN` labels
  - Identifiers are keyed by 31-bit FNV-1a hash (no collision check)
