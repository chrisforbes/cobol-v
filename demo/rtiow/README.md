# Ray Tracing in One Weekend, in COBOL-V

A port of Peter Shirley's [_Ray Tracing in One Weekend_](https://raytracing.github.io/books/RayTracingInOneWeekend.html)
to COBOL-V compute shaders, as a stress test of the compiler and its ray query support.

Each sphere is an AABB in a hardware acceleration structure. The shader walks the candidate
boxes with `READ ... NEXT CANDIDATE`, runs the book's ray-sphere test itself, and commits hits
with `GENERATE`, so the traversal plays the part of the book's `hittable_list`. The book's
recursive `ray_color()` becomes a bounce loop, since SPIR-V has no recursion.

| Shader | Chapters | Scenes |
| --- | --- | --- |
| `ch02_gradient.cob` | 2: output an image | any |
| `ch04_sky.cob` | 4: rays, camera, background | any |
| `ch06_normals.cob` | 5-6: spheres, normals, hittable list | `one-sphere`, `two-spheres` |
| `ch08_antialias.cob` | 7-8: camera, antialiasing | `two-spheres` |
| `ch14_final.cob` | 9-14: materials, positionable camera, defocus blur | `two-spheres`, `materials`, `materials-view`, `materials-dof`, `final` |

## Running

Building the `rtiow_runner` target (Windows, Vulkan SDK) compiles and validates every shader
into `build/rtiow/`. The runner needs a GPU with `VK_KHR_ray_query`.

```sh
build/Debug/rtiow_runner build/rtiow/ch14_final.spv final cover.ppm --samples 50 --passes 10 --depth 50 --gamma
python demo/rtiow/ppm2png.py cover.ppm
```

`--samples` is per dispatch and `--passes` dispatches are averaged, which keeps each dispatch
short. `--gamma` applies the book's gamma correction from chapter 9.5 onwards. Run the runner
without arguments for the full list of options.
