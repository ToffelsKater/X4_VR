# X4 frame map

Made by `tools/frame_map.py` from an `observe.ps1 -Inventory` run.

## Device and resources

- Multiview: supported 1, up to 32 views; enabled by X4: 0 (-1 = not in its chain).
- Device feature chain (sType): [48, 48, 51, 49, 1000238000]
- Swapchain: 3840x2160, 1 layer(s), at least 3 images, present mode 0.
- Texture tables: binding 5 type 2 count 53306, binding 6 type 3 count 53306, binding 7 type 2 count 53306, binding 8 type 3 count 53306
- Highest table entry written: binding 2 type 10: 58, binding 3 type 10: 58, binding 4 type 0: 18, binding 5 type 2: 10941, binding 6 type 3: 10808, binding 7 type 2: 10941, binding 8 type 3: 10808
- vkUpdateDescriptorSets copies used: False
- Memory allocations from 1 MiB: 22 x 253.4 MiB, 13 x 8.0 MiB, 10 x 31.9 MiB, 9 x 15.9 MiB, 8 x 63.8 MiB, 8 x 16.9 MiB, 6 x 7.8 MiB, 4 x 4.7 MiB
- Attachment or storage images with layers: 2 x RGBA16F 512x512 layers 6 flags 16
- Render passes used with both plain and layered targets: 0 (each needs a single-view and a two-view version).

## Frame at present 120

6 per eye, 1 transfer.

| # | Command | Size | Targets | Draws | Class |
|---|---|---|---|---|---|
| 0 | pass | 3840x2160 | D32F RGBA16F RGBA16F RG16F RG16F |  | per eye |
| 1 | pass x2 | 3840x2160 | D32F RGBA16F RGBA16F RGBA16F RG16F RG16F (4 inputs) |  | per eye |
| 2 | clear_color | 1 regions | - [0+0] to BGRA8s 3840x2160 [0+1] |  | transfer |
| 3 | pass | 3840x2160 | D32F RGBA16F RGBA16F RGBA16F RG16F RG16F (4 inputs) |  | per eye |
| 4 | pass | 3840x2160 | BGRA8s | 1 | per eye |
| 5 | pass | 3840x2160 | BGRA8 | 1 | per eye |

Other: layers 0+1: 23

## Frame at present 268

6 per eye, 2 transfer.

| # | Command | Size | Targets | Draws | Class |
|---|---|---|---|---|---|
| 0 | upload | 1 regions | - [0+0] to BGRA8 1920x1080 [0+1] |  | transfer |
| 1 | pass | 3840x2160 | D32F RGBA16F RGBA16F RG16F RG16F |  | per eye |
| 2 | pass x2 | 3840x2160 | D32F RGBA16F RGBA16F RGBA16F RG16F RG16F (4 inputs) |  | per eye |
| 3 | clear_color | 1 regions | - [0+0] to BGRA8s 3840x2160 [0+1] |  | transfer |
| 4 | pass | 3840x2160 | D32F RGBA16F RGBA16F RGBA16F RG16F RG16F (4 inputs) | 1 | per eye |
| 5 | pass | 3840x2160 | BGRA8s | 1 | per eye |
| 6 | pass | 3840x2160 | BGRA8 | 1 | per eye |

Other: layers 0+1: 25

## Frame at present 388

8 per eye, 2 transfer.

| # | Command | Size | Targets | Draws | Class |
|---|---|---|---|---|---|
| 0 | pass x2 | 3840x2160 | D32F RGBA16F RGBA16F RGBA16F RG16F RG16F (4 inputs) | 2 | per eye |
| 1 | copy | 1 regions | RGBA16F 3840x2160 [0+1] to RGBA16F 512x512 [0+1] |  | transfer |
| 2 | pass | 3840x2160 | D32F RGBA16F RGBA16F RG16F RG16F |  | per eye |
| 3 | pass x2 | 3840x2160 | D32F RGBA16F RGBA16F RGBA16F RG16F RG16F (4 inputs) |  | per eye |
| 4 | clear_color | 1 regions | - [0+0] to BGRA8s 3840x2160 [0+1] |  | transfer |
| 5 | pass | 3840x2160 | D32F RGBA16F RGBA16F RGBA16F RG16F RG16F (4 inputs) | 1 | per eye |
| 6 | pass | 3840x2160 | BGRA8s | 1 | per eye |
| 7 | pass | 3840x2160 | BGRA8 | 1 | per eye |

Other: layers 0+1: 28, layers 0+6: 1

## Frame at present 519

6 per eye, 1 compute, 1 transfer.

| # | Command | Size | Targets | Draws | Class |
|---|---|---|---|---|---|
| 0 | dispatch | 32x32x1 | pipeline 205bc3c00d0 |  | compute |
| 1 | pass | 3840x2160 | D32F RGBA16F RGBA16F RG16F RG16F |  | per eye |
| 2 | pass x2 | 3840x2160 | D32F RGBA16F RGBA16F RGBA16F RG16F RG16F (4 inputs) |  | per eye |
| 3 | clear_color | 1 regions | - [0+0] to BGRA8s 3840x2160 [0+1] |  | transfer |
| 4 | pass | 3840x2160 | D32F RGBA16F RGBA16F RGBA16F RG16F RG16F (4 inputs) | 1 | per eye |
| 5 | pass | 3840x2160 | BGRA8s | 1 | per eye |
| 6 | pass | 3840x2160 | BGRA8 | 1 | per eye |

Other: layers 0+1: 23

## Frame at present 5565

1 transfer, 1 per eye.

| # | Command | Size | Targets | Draws | Class |
|---|---|---|---|---|---|
| 0 | clear_color | 1 regions | - [0+0] to RGBA16F 512x512 [0+6] |  | transfer |
| 1 | pass | 3840x2160 | BGRA8 | 1 | per eye |

Other: layers 0+6: 1

## Frame at present 5685

38 per eye, 7 transfer.

| # | Command | Size | Targets | Draws | Class |
|---|---|---|---|---|---|
| 0 | pass x3 | 4096x1 | RGBA16F |  | per eye |
| 1 | clear_depth x5 | 1 regions | - [0+0] to D16 2048x2048 [0+1] |  | transfer |
| 2 | pass | 3840x2160 | D32F RGBA16F RGBA16F RG16F RG16F |  | per eye |
| 3 | pass x3 | 3840x2160 | D32F RGBA16F RGBA16F RGBA16F RG16F RG16F (4 inputs) |  | per eye |
| 4 | pass x8 | 960x540 | RGBA16F |  | per eye |
| 5 | pass | 3840x2160 | D32F RGBA16F RGBA16F RGBA16F RG16F RG16F (4 inputs) |  | per eye |
| 6 | pass | 3840x2160 | RGBA16F RGBA16F (1 inputs) |  | per eye |
| 7 | pass | 3840x2160 | D32F RGBA16F RGBA16F RGBA16F RG16F RG16F (4 inputs) |  | per eye |
| 8 | copy | 1 regions | RGBA16F 3840x2160 [0+1] to RGBA16F 3840x2160 [0+1] |  | transfer |
| 9 | pass | 1920x1080 | RGBA16F |  | per eye |
| 10 | pass | 960x540 | RGBA16F |  | per eye |
| 11 | pass | 480x270 | RGBA16F |  | per eye |
| 12 | pass | 240x135 | RGBA16F |  | per eye |
| 13 | pass | 120x67 | RGBA16F |  | per eye |
| 14 | pass | 60x33 | RGBA16F |  | per eye |
| 15 | pass | 30x16 | RGBA16F |  | per eye |
| 16 | pass | 15x8 | RGBA16F |  | per eye |
| 17 | pass | 7x4 | RGBA16F |  | per eye |
| 18 | pass | 15x8 | RGBA16F |  | per eye |
| 19 | pass | 30x16 | RGBA16F |  | per eye |
| 20 | pass | 60x33 | RGBA16F |  | per eye |
| 21 | pass | 120x67 | RGBA16F |  | per eye |
| 22 | pass | 240x135 | RGBA16F |  | per eye |
| 23 | pass | 480x270 | RGBA16F |  | per eye |
| 24 | pass | 960x540 | RGBA16F |  | per eye |
| 25 | pass | 3840x2160 | D32F RGBA16F RGBA16F RGBA16F RG16F RG16F (4 inputs) |  | per eye |
| 26 | pass | 3840x2160 | RGBA16F RGBA16F (1 inputs) |  | per eye |
| 27 | clear_color | 1 regions | - [0+0] to BGRA8s 3840x2160 [0+1] |  | transfer |
| 28 | pass | 3840x2160 | BGRA8s | 1 | per eye |
| 29 | pass | 3840x2160 | BGRA8 | 1 | per eye |

Other: layers 0+1: 92

## Frame at present 6289

39 per eye, 6 transfer, 1 shared.

| # | Command | Size | Targets | Draws | Class |
|---|---|---|---|---|---|
| 0 | pass x3 | 4096x1 | RGBA16F |  | per eye |
| 1 | pass | 2048x2048 | D16 |  | shared |
| 2 | clear_depth x4 | 1 regions | - [0+0] to D16 2048x2048 [0+1] |  | transfer |
| 3 | pass | 3840x2160 | D32F RGBA16F RGBA16F RG16F RG16F |  | per eye |
| 4 | pass x4 | 3840x2160 | D32F RGBA16F RGBA16F RGBA16F RG16F RG16F (4 inputs) |  | per eye |
| 5 | pass x8 | 960x540 | RGBA16F |  | per eye |
| 6 | pass | 3840x2160 | D32F RGBA16F RGBA16F RGBA16F RG16F RG16F (4 inputs) |  | per eye |
| 7 | pass | 3840x2160 | RGBA16F RGBA16F (1 inputs) |  | per eye |
| 8 | pass | 3840x2160 | D32F RGBA16F RGBA16F RGBA16F RG16F RG16F (4 inputs) |  | per eye |
| 9 | copy | 1 regions | RGBA16F 3840x2160 [0+1] to RGBA16F 3840x2160 [0+1] |  | transfer |
| 10 | pass | 1920x1080 | RGBA16F |  | per eye |
| 11 | pass | 960x540 | RGBA16F |  | per eye |
| 12 | pass | 480x270 | RGBA16F |  | per eye |
| 13 | pass | 240x135 | RGBA16F |  | per eye |
| 14 | pass | 120x67 | RGBA16F |  | per eye |
| 15 | pass | 60x33 | RGBA16F |  | per eye |
| 16 | pass | 30x16 | RGBA16F |  | per eye |
| 17 | pass | 15x8 | RGBA16F |  | per eye |
| 18 | pass | 7x4 | RGBA16F |  | per eye |
| 19 | pass | 15x8 | RGBA16F |  | per eye |
| 20 | pass | 30x16 | RGBA16F |  | per eye |
| 21 | pass | 60x33 | RGBA16F |  | per eye |
| 22 | pass | 120x67 | RGBA16F |  | per eye |
| 23 | pass | 240x135 | RGBA16F |  | per eye |
| 24 | pass | 480x270 | RGBA16F |  | per eye |
| 25 | pass | 960x540 | RGBA16F |  | per eye |
| 26 | pass | 3840x2160 | D32F RGBA16F RGBA16F RGBA16F RG16F RG16F (4 inputs) |  | per eye |
| 27 | pass | 3840x2160 | RGBA16F RGBA16F (1 inputs) |  | per eye |
| 28 | clear_color | 1 regions | - [0+0] to BGRA8s 3840x2160 [0+1] |  | transfer |
| 29 | pass | 3840x2160 | BGRA8s | 1 | per eye |
| 30 | pass | 3840x2160 | BGRA8 | 1 | per eye |

Other: layers 0+1: 92

## Frame at present 6945

39 per eye, 5 shared, 2 transfer.

| # | Command | Size | Targets | Draws | Class |
|---|---|---|---|---|---|
| 0 | pass x3 | 4096x1 | RGBA16F |  | per eye |
| 1 | pass x5 | 2048x2048 | D16 |  | shared |
| 2 | pass | 3840x2160 | D32F RGBA16F RGBA16F RG16F RG16F |  | per eye |
| 3 | pass x4 | 3840x2160 | D32F RGBA16F RGBA16F RGBA16F RG16F RG16F (4 inputs) |  | per eye |
| 4 | pass x8 | 960x540 | RGBA16F |  | per eye |
| 5 | pass | 3840x2160 | D32F RGBA16F RGBA16F RGBA16F RG16F RG16F (4 inputs) |  | per eye |
| 6 | pass | 3840x2160 | RGBA16F RGBA16F (1 inputs) |  | per eye |
| 7 | pass | 3840x2160 | D32F RGBA16F RGBA16F RGBA16F RG16F RG16F (4 inputs) | 10 | per eye |
| 8 | copy | 1 regions | RGBA16F 3840x2160 [0+1] to RGBA16F 3840x2160 [0+1] |  | transfer |
| 9 | pass | 1920x1080 | RGBA16F |  | per eye |
| 10 | pass | 960x540 | RGBA16F |  | per eye |
| 11 | pass | 480x270 | RGBA16F |  | per eye |
| 12 | pass | 240x135 | RGBA16F |  | per eye |
| 13 | pass | 120x67 | RGBA16F |  | per eye |
| 14 | pass | 60x33 | RGBA16F |  | per eye |
| 15 | pass | 30x16 | RGBA16F |  | per eye |
| 16 | pass | 15x8 | RGBA16F |  | per eye |
| 17 | pass | 7x4 | RGBA16F |  | per eye |
| 18 | pass | 15x8 | RGBA16F |  | per eye |
| 19 | pass | 30x16 | RGBA16F |  | per eye |
| 20 | pass | 60x33 | RGBA16F |  | per eye |
| 21 | pass | 120x67 | RGBA16F |  | per eye |
| 22 | pass | 240x135 | RGBA16F |  | per eye |
| 23 | pass | 480x270 | RGBA16F |  | per eye |
| 24 | pass | 960x540 | RGBA16F |  | per eye |
| 25 | pass | 3840x2160 | D32F RGBA16F RGBA16F RGBA16F RG16F RG16F (4 inputs) |  | per eye |
| 26 | pass | 3840x2160 | RGBA16F RGBA16F (1 inputs) |  | per eye |
| 27 | clear_color | 1 regions | - [0+0] to BGRA8s 3840x2160 [0+1] |  | transfer |
| 28 | pass | 3840x2160 | BGRA8s | 1 | per eye |
| 29 | pass | 3840x2160 | BGRA8 | 1 | per eye |

Other: layers 0+1: 92

## Frame at present 7403

42 per eye, 5 shared, 2 transfer.

| # | Command | Size | Targets | Draws | Class |
|---|---|---|---|---|---|
| 0 | pass x3 | 4096x1 | RGBA16F | 3 | per eye |
| 1 | pass x5 | 2048x2048 | D16 |  | shared |
| 2 | pass | 3840x2160 | D32F RGBA16F RGBA16F RG16F RG16F | 11 | per eye |
| 3 | pass x4 | 3840x2160 | D32F RGBA16F RGBA16F RGBA16F RG16F RG16F (4 inputs) | 7 | per eye |
| 4 | pass x8 | 960x540 | RGBA16F | 8 | per eye |
| 5 | pass x2 | 3840x2160 | R16F |  | per eye |
| 6 | pass | 3840x2160 | D32F RGBA16F RGBA16F RGBA16F RG16F RG16F (4 inputs) | 1 | per eye |
| 7 | pass | 3840x2160 | RGBA16F RGBA16F (1 inputs) |  | per eye |
| 8 | pass | 3840x2160 | D32F RGBA16F RGBA16F RGBA16F RG16F RG16F (4 inputs) | 326 | per eye |
| 9 | copy | 1 regions | RGBA16F 3840x2160 [0+1] to RGBA16F 3840x2160 [0+1] |  | transfer |
| 10 | pass | 1920x1080 | RGBA16F | 1 | per eye |
| 11 | pass | 960x540 | RGBA16F | 1 | per eye |
| 12 | pass | 480x270 | RGBA16F | 1 | per eye |
| 13 | pass | 240x135 | RGBA16F | 1 | per eye |
| 14 | pass | 120x67 | RGBA16F | 1 | per eye |
| 15 | pass | 60x33 | RGBA16F | 1 | per eye |
| 16 | pass | 30x16 | RGBA16F | 1 | per eye |
| 17 | pass | 15x8 | RGBA16F | 1 | per eye |
| 18 | pass | 7x4 | RGBA16F | 1 | per eye |
| 19 | pass | 15x8 | RGBA16F | 1 | per eye |
| 20 | pass | 30x16 | RGBA16F | 1 | per eye |
| 21 | pass | 60x33 | RGBA16F | 1 | per eye |
| 22 | pass | 120x67 | RGBA16F | 1 | per eye |
| 23 | pass | 240x135 | RGBA16F | 1 | per eye |
| 24 | pass | 480x270 | RGBA16F | 1 | per eye |
| 25 | pass | 960x540 | RGBA16F | 1 | per eye |
| 26 | pass | 3840x2160 | D32F RGBA16F RGBA16F RGBA16F RG16F RG16F (4 inputs) | 1 | per eye |
| 27 | pass | 3840x2160 | RGBA16F RGBA16F (1 inputs) | 1 | per eye |
| 28 | clear_color | 1 regions | - [0+0] to BGRA8s 3840x2160 [0+1] |  | transfer |
| 29 | pass | 3840x2160 | D32F RGBA16F RGBA16F RGBA16F RG16F RG16F (4 inputs) | 17 | per eye |
| 30 | pass | 3840x2160 | BGRA8s | 1 | per eye |
| 31 | pass | 3840x2160 | BGRA8 | 1 | per eye |

Other: layers 0+1: 100

## Frame at present 7530

41 per eye, 5 shared, 4 transfer.

| # | Command | Size | Targets | Draws | Class |
|---|---|---|---|---|---|
| 0 | upload | 1 regions | - [0+0] to RGBA16F 8x8 [0+1] |  | transfer |
| 1 | pass x2 | 3840x2160 | D32F RGBA16F RGBA16F RGBA16F RG16F RG16F (4 inputs) | 3 | per eye |
| 2 | copy | 1 regions | RGBA16F 3840x2160 [0+1] to RGBA16F 512x512 [0+1] |  | transfer |
| 3 | pass x5 | 2048x2048 | D16 | 19 | shared |
| 4 | pass | 3840x2160 | D32F RGBA16F RGBA16F RG16F RG16F | 15 | per eye |
| 5 | pass x4 | 3840x2160 | D32F RGBA16F RGBA16F RGBA16F RG16F RG16F (4 inputs) | 12 | per eye |
| 6 | pass x8 | 960x540 | RGBA16F | 8 | per eye |
| 7 | pass x2 | 3840x2160 | R16F | 2 | per eye |
| 8 | pass | 3840x2160 | D32F RGBA16F RGBA16F RGBA16F RG16F RG16F (4 inputs) | 1 | per eye |
| 9 | pass | 3840x2160 | RGBA16F RGBA16F (1 inputs) | 1 | per eye |
| 10 | pass | 3840x2160 | D32F RGBA16F RGBA16F RGBA16F RG16F RG16F (4 inputs) | 326 | per eye |
| 11 | copy | 1 regions | RGBA16F 3840x2160 [0+1] to RGBA16F 3840x2160 [0+1] |  | transfer |
| 12 | pass | 1920x1080 | RGBA16F | 1 | per eye |
| 13 | pass | 960x540 | RGBA16F | 1 | per eye |
| 14 | pass | 480x270 | RGBA16F | 1 | per eye |
| 15 | pass | 240x135 | RGBA16F | 1 | per eye |
| 16 | pass | 120x67 | RGBA16F | 1 | per eye |
| 17 | pass | 60x33 | RGBA16F | 1 | per eye |
| 18 | pass | 30x16 | RGBA16F | 1 | per eye |
| 19 | pass | 15x8 | RGBA16F | 1 | per eye |
| 20 | pass | 7x4 | RGBA16F | 1 | per eye |
| 21 | pass | 15x8 | RGBA16F | 1 | per eye |
| 22 | pass | 30x16 | RGBA16F | 1 | per eye |
| 23 | pass | 60x33 | RGBA16F | 1 | per eye |
| 24 | pass | 120x67 | RGBA16F | 1 | per eye |
| 25 | pass | 240x135 | RGBA16F | 1 | per eye |
| 26 | pass | 480x270 | RGBA16F | 1 | per eye |
| 27 | pass | 960x540 | RGBA16F | 1 | per eye |
| 28 | pass | 3840x2160 | D32F RGBA16F RGBA16F RGBA16F RG16F RG16F (4 inputs) | 1 | per eye |
| 29 | pass | 3840x2160 | RGBA16F RGBA16F (1 inputs) | 1 | per eye |
| 30 | clear_color | 1 regions | - [0+0] to BGRA8s 3840x2160 [0+1] |  | transfer |
| 31 | pass | 3840x2160 | D32F RGBA16F RGBA16F RGBA16F RG16F RG16F (4 inputs) | 17 | per eye |
| 32 | pass | 3840x2160 | BGRA8s | 1 | per eye |
| 33 | pass | 3840x2160 | BGRA8 | 1 | per eye |

Other: layers 0+1: 104, layers 0+6: 1

## Frame at present 7650

40 per eye, 5 shared, 2 transfer.

| # | Command | Size | Targets | Draws | Class |
|---|---|---|---|---|---|
| 0 | pass x5 | 2048x2048 | D16 | 19 | shared |
| 1 | pass | 3840x2160 | D32F RGBA16F RGBA16F RG16F RG16F | 15 | per eye |
| 2 | pass x4 | 3840x2160 | D32F RGBA16F RGBA16F RGBA16F RG16F RG16F (4 inputs) | 12 | per eye |
| 3 | pass x8 | 960x540 | RGBA16F | 8 | per eye |
| 4 | pass x2 | 3840x2160 | R16F | 2 | per eye |
| 5 | pass | 3840x2160 | D32F RGBA16F RGBA16F RGBA16F RG16F RG16F (4 inputs) | 1 | per eye |
| 6 | pass | 3840x2160 | RGBA16F RGBA16F (1 inputs) | 1 | per eye |
| 7 | pass | 3840x2160 | D32F RGBA16F RGBA16F RGBA16F RG16F RG16F (4 inputs) | 326 | per eye |
| 8 | copy | 1 regions | RGBA16F 3840x2160 [0+1] to RGBA16F 3840x2160 [0+1] |  | transfer |
| 9 | pass | 1920x1080 | RGBA16F | 1 | per eye |
| 10 | pass | 960x540 | RGBA16F | 1 | per eye |
| 11 | pass | 480x270 | RGBA16F | 1 | per eye |
| 12 | pass | 240x135 | RGBA16F | 1 | per eye |
| 13 | pass | 120x67 | RGBA16F | 1 | per eye |
| 14 | pass | 60x33 | RGBA16F | 1 | per eye |
| 15 | pass | 30x16 | RGBA16F | 1 | per eye |
| 16 | pass | 15x8 | RGBA16F | 1 | per eye |
| 17 | pass | 7x4 | RGBA16F | 1 | per eye |
| 18 | pass | 15x8 | RGBA16F | 1 | per eye |
| 19 | pass | 30x16 | RGBA16F | 1 | per eye |
| 20 | pass | 60x33 | RGBA16F | 1 | per eye |
| 21 | pass | 120x67 | RGBA16F | 1 | per eye |
| 22 | pass | 240x135 | RGBA16F | 1 | per eye |
| 23 | pass | 480x270 | RGBA16F | 1 | per eye |
| 24 | pass | 960x540 | RGBA16F | 1 | per eye |
| 25 | pass | 3840x2160 | D32F RGBA16F RGBA16F RGBA16F RG16F RG16F (4 inputs) | 1 | per eye |
| 26 | pass | 3840x2160 | RGBA16F RGBA16F (1 inputs) | 1 | per eye |
| 27 | clear_color | 1 regions | - [0+0] to BGRA8s 3840x2160 [0+1] |  | transfer |
| 28 | pass | 3840x2160 | D32F RGBA16F RGBA16F RGBA16F RG16F RG16F (4 inputs) | 17 | per eye |
| 29 | pass x2 | 3840x2160 | BGRA8s | 43 | per eye |
| 30 | pass | 3840x2160 | BGRA8 | 1 | per eye |

Other: layers 0+1: 97

## Frame at present 9430

7 per eye, 2 transfer.

| # | Command | Size | Targets | Draws | Class |
|---|---|---|---|---|---|
| 0 | upload | 1 regions | - [0+0] to RGBA16F 8x8 [0+1] |  | transfer |
| 1 | pass | 3840x2160 | D32F RGBA16F RGBA16F RG16F RG16F |  | per eye |
| 2 | pass x4 | 3840x2160 | D32F RGBA16F RGBA16F RGBA16F RG16F RG16F (4 inputs) |  | per eye |
| 3 | clear_color | 1 regions | - [0+0] to BGRA8s 3840x2160 [0+1] |  | transfer |
| 4 | pass | 3840x2160 | BGRA8s | 1 | per eye |
| 5 | pass | 3840x2160 | BGRA8 | 1 | per eye |

Other: layers 0+1: 29

## Frame at present 12586

37 per eye, 8 transfer, 3 shared.

| # | Command | Size | Targets | Draws | Class |
|---|---|---|---|---|---|
| 0 | upload | 1 regions | - [0+0] to RGBA16F 768x512 [0+1] |  | transfer |
| 1 | upload | 1 regions | - [0+0] to RGBA16F 768x428 [0+1] |  | transfer |
| 2 | upload x2 | 1 regions | - [0+0] to RGBA16F 768x512 [0+1] |  | transfer |
| 3 | pass | 4096x1 | RGBA16F |  | per eye |
| 4 | pass x3 | 2048x2048 | D16 | 45 | shared |
| 5 | clear_depth x2 | 1 regions | - [0+0] to D16 2048x2048 [0+1] |  | transfer |
| 6 | pass | 3840x2160 | D32F RGBA16F RGBA16F RG16F RG16F | 27 | per eye |
| 7 | pass x4 | 3840x2160 | D32F RGBA16F RGBA16F RGBA16F RG16F RG16F (4 inputs) | 14 | per eye |
| 8 | pass x8 | 960x540 | RGBA16F | 8 | per eye |
| 9 | pass | 3840x2160 | D32F RGBA16F RGBA16F RGBA16F RG16F RG16F (4 inputs) | 1 | per eye |
| 10 | pass | 3840x2160 | RGBA16F RGBA16F (1 inputs) |  | per eye |
| 11 | pass | 3840x2160 | D32F RGBA16F RGBA16F RGBA16F RG16F RG16F (4 inputs) | 4 | per eye |
| 12 | copy | 1 regions | RGBA16F 3840x2160 [0+1] to RGBA16F 3840x2160 [0+1] |  | transfer |
| 13 | pass | 1920x1080 | RGBA16F | 1 | per eye |
| 14 | pass | 960x540 | RGBA16F | 1 | per eye |
| 15 | pass | 480x270 | RGBA16F | 1 | per eye |
| 16 | pass | 240x135 | RGBA16F | 1 | per eye |
| 17 | pass | 120x67 | RGBA16F | 1 | per eye |
| 18 | pass | 60x33 | RGBA16F | 1 | per eye |
| 19 | pass | 30x16 | RGBA16F | 1 | per eye |
| 20 | pass | 15x8 | RGBA16F | 1 | per eye |
| 21 | pass | 7x4 | RGBA16F | 1 | per eye |
| 22 | pass | 15x8 | RGBA16F | 1 | per eye |
| 23 | pass | 30x16 | RGBA16F | 1 | per eye |
| 24 | pass | 60x33 | RGBA16F | 1 | per eye |
| 25 | pass | 120x67 | RGBA16F | 1 | per eye |
| 26 | pass | 240x135 | RGBA16F | 1 | per eye |
| 27 | pass | 480x270 | RGBA16F | 1 | per eye |
| 28 | pass | 960x540 | RGBA16F | 1 | per eye |
| 29 | pass | 3840x2160 | D32F RGBA16F RGBA16F RGBA16F RG16F RG16F (4 inputs) | 1 | per eye |
| 30 | pass | 3840x2160 | RGBA16F RGBA16F (1 inputs) | 1 | per eye |
| 31 | clear_color | 1 regions | - [0+0] to BGRA8s 3840x2160 [0+1] |  | transfer |
| 32 | pass x2 | 3840x2160 | BGRA8s | 6 | per eye |

Other: layers 0+1: 102

## Frame at present 13038

40 per eye, 4 transfer, 3 shared, 1 compute.

| # | Command | Size | Targets | Draws | Class |
|---|---|---|---|---|---|
| 0 | dispatch | 1x1x1 | pipeline 205bd4500d0 |  | compute |
| 1 | pass x3 | 2048x2048 | D16 | 65 | shared |
| 2 | clear_depth x2 | 1 regions | - [0+0] to D16 2048x2048 [0+1] |  | transfer |
| 3 | pass | 3840x2160 | D32F RGBA16F RGBA16F RG16F RG16F | 59 | per eye |
| 4 | pass x5 | 3840x2160 | D32F RGBA16F RGBA16F RGBA16F RG16F RG16F (4 inputs) | 118 | per eye |
| 5 | pass x8 | 960x540 | RGBA16F | 8 | per eye |
| 6 | pass x2 | 3840x2160 | R16F | 2 | per eye |
| 7 | pass | 3840x2160 | D32F RGBA16F RGBA16F RGBA16F RG16F RG16F (4 inputs) | 1 | per eye |
| 8 | pass | 3840x2160 | RGBA16F RGBA16F (1 inputs) | 1 | per eye |
| 9 | pass | 3840x2160 | D32F RGBA16F RGBA16F RGBA16F RG16F RG16F (4 inputs) | 134 | per eye |
| 10 | copy | 1 regions | RGBA16F 3840x2160 [0+1] to RGBA16F 3840x2160 [0+1] |  | transfer |
| 11 | pass | 1920x1080 | RGBA16F | 1 | per eye |
| 12 | pass | 960x540 | RGBA16F | 1 | per eye |
| 13 | pass | 480x270 | RGBA16F | 1 | per eye |
| 14 | pass | 240x135 | RGBA16F | 1 | per eye |
| 15 | pass | 120x67 | RGBA16F | 1 | per eye |
| 16 | pass | 60x33 | RGBA16F | 1 | per eye |
| 17 | pass | 30x16 | RGBA16F | 1 | per eye |
| 18 | pass | 15x8 | RGBA16F | 1 | per eye |
| 19 | pass | 7x4 | RGBA16F | 1 | per eye |
| 20 | pass | 15x8 | RGBA16F | 1 | per eye |
| 21 | pass | 30x16 | RGBA16F | 1 | per eye |
| 22 | pass | 60x33 | RGBA16F | 1 | per eye |
| 23 | pass | 120x67 | RGBA16F | 1 | per eye |
| 24 | pass | 240x135 | RGBA16F | 1 | per eye |
| 25 | pass | 480x270 | RGBA16F | 1 | per eye |
| 26 | pass | 960x540 | RGBA16F | 1 | per eye |
| 27 | pass | 3840x2160 | D32F RGBA16F RGBA16F RGBA16F RG16F RG16F (4 inputs) | 1 | per eye |
| 28 | pass | 3840x2160 | RGBA16F RGBA16F (1 inputs) | 1 | per eye |
| 29 | clear_color | 1 regions | - [0+0] to BGRA8s 3840x2160 [0+1] |  | transfer |
| 30 | pass x2 | 3840x2160 | BGRA8s | 16 | per eye |
| 31 | pass | 3840x2160 | BGRA8 | 1 | per eye |

Other: layers 0+1: 97, layers 0+6: 1

## Frame at present 14245

41 per eye, 4 transfer, 3 shared.

| # | Command | Size | Targets | Draws | Class |
|---|---|---|---|---|---|
| 0 | pass x3 | 2048x2048 | D16 | 88 | shared |
| 1 | clear_depth x2 | 1 regions | - [0+0] to D16 2048x2048 [0+1] |  | transfer |
| 2 | pass | 3840x2160 | D32F RGBA16F RGBA16F RG16F RG16F | 59 | per eye |
| 3 | pass x5 | 3840x2160 | D32F RGBA16F RGBA16F RGBA16F RG16F RG16F (4 inputs) | 121 | per eye |
| 4 | pass x8 | 960x540 | RGBA16F | 8 | per eye |
| 5 | pass x2 | 3840x2160 | R16F | 2 | per eye |
| 6 | pass | 3840x2160 | D32F RGBA16F RGBA16F RGBA16F RG16F RG16F (4 inputs) | 1 | per eye |
| 7 | pass | 3840x2160 | RGBA16F RGBA16F (1 inputs) | 1 | per eye |
| 8 | pass | 3840x2160 | D32F RGBA16F RGBA16F RGBA16F RG16F RG16F (4 inputs) | 133 | per eye |
| 9 | copy | 1 regions | RGBA16F 3840x2160 [0+1] to RGBA16F 3840x2160 [0+1] |  | transfer |
| 10 | pass | 1920x1080 | RGBA16F | 1 | per eye |
| 11 | pass | 960x540 | RGBA16F | 1 | per eye |
| 12 | pass | 480x270 | RGBA16F | 1 | per eye |
| 13 | pass | 240x135 | RGBA16F | 1 | per eye |
| 14 | pass | 120x67 | RGBA16F | 1 | per eye |
| 15 | pass | 60x33 | RGBA16F | 1 | per eye |
| 16 | pass | 30x16 | RGBA16F | 1 | per eye |
| 17 | pass | 15x8 | RGBA16F | 1 | per eye |
| 18 | pass | 7x4 | RGBA16F | 1 | per eye |
| 19 | pass | 15x8 | RGBA16F | 1 | per eye |
| 20 | pass | 30x16 | RGBA16F | 1 | per eye |
| 21 | pass | 60x33 | RGBA16F | 1 | per eye |
| 22 | pass | 120x67 | RGBA16F | 1 | per eye |
| 23 | pass | 240x135 | RGBA16F | 1 | per eye |
| 24 | pass | 480x270 | RGBA16F | 1 | per eye |
| 25 | pass | 960x540 | RGBA16F | 1 | per eye |
| 26 | pass | 3840x2160 | D32F RGBA16F RGBA16F RGBA16F RG16F RG16F (4 inputs) | 1 | per eye |
| 27 | pass | 3840x2160 | D32F R8 |  | per eye |
| 28 | pass | 3840x2160 | D32F RGBA16F RGBA16F RGBA16F RG16F RG16F (4 inputs) |  | per eye |
| 29 | pass | 3840x2160 | RGBA16F RGBA16F (1 inputs) | 1 | per eye |
| 30 | clear_color | 1 regions | - [0+0] to BGRA8s 3840x2160 [0+1] |  | transfer |
| 31 | pass | 3840x2160 | BGRA8s | 15 | per eye |
| 32 | pass | 3840x2160 | BGRA8 | 1 | per eye |

Other: layers 0+1: 98

## Frame at present 14822

44 per eye, 5 shared, 3 transfer.

| # | Command | Size | Targets | Draws | Class |
|---|---|---|---|---|---|
| 0 | pass x5 | 3840x2160 | D32F RGBA16F RGBA16F RGBA16F RG16F RG16F (4 inputs) |  | per eye |
| 1 | copy | 1 regions | RGBA16F 3840x2160 [0+1] to RGBA16F 768x512 [0+1] |  | transfer |
| 2 | pass x5 | 2048x2048 | D16 | 179 | shared |
| 3 | pass | 3840x2160 | D32F RGBA16F RGBA16F RG16F RG16F | 65 | per eye |
| 4 | pass x5 | 3840x2160 | D32F RGBA16F RGBA16F RGBA16F RG16F RG16F (4 inputs) | 121 | per eye |
| 5 | pass x8 | 960x540 | RGBA16F | 8 | per eye |
| 6 | pass x2 | 3840x2160 | R16F | 2 | per eye |
| 7 | pass | 3840x2160 | D32F RGBA16F RGBA16F RGBA16F RG16F RG16F (4 inputs) | 1 | per eye |
| 8 | pass | 3840x2160 | RGBA16F RGBA16F (1 inputs) | 1 | per eye |
| 9 | pass | 3840x2160 | D32F RGBA16F RGBA16F RGBA16F RG16F RG16F (4 inputs) | 134 | per eye |
| 10 | copy | 1 regions | RGBA16F 3840x2160 [0+1] to RGBA16F 3840x2160 [0+1] |  | transfer |
| 11 | pass | 1920x1080 | RGBA16F | 1 | per eye |
| 12 | pass | 960x540 | RGBA16F | 1 | per eye |
| 13 | pass | 480x270 | RGBA16F | 1 | per eye |
| 14 | pass | 240x135 | RGBA16F | 1 | per eye |
| 15 | pass | 120x67 | RGBA16F | 1 | per eye |
| 16 | pass | 60x33 | RGBA16F | 1 | per eye |
| 17 | pass | 30x16 | RGBA16F | 1 | per eye |
| 18 | pass | 15x8 | RGBA16F | 1 | per eye |
| 19 | pass | 7x4 | RGBA16F | 1 | per eye |
| 20 | pass | 15x8 | RGBA16F | 1 | per eye |
| 21 | pass | 30x16 | RGBA16F | 1 | per eye |
| 22 | pass | 60x33 | RGBA16F | 1 | per eye |
| 23 | pass | 120x67 | RGBA16F | 1 | per eye |
| 24 | pass | 240x135 | RGBA16F | 1 | per eye |
| 25 | pass | 480x270 | RGBA16F | 1 | per eye |
| 26 | pass | 960x540 | RGBA16F | 1 | per eye |
| 27 | pass | 3840x2160 | D32F RGBA16F RGBA16F RGBA16F RG16F RG16F (4 inputs) | 1 | per eye |
| 28 | pass | 3840x2160 | RGBA16F RGBA16F (1 inputs) | 1 | per eye |
| 29 | clear_color | 1 regions | - [0+0] to BGRA8s 3840x2160 [0+1] |  | transfer |
| 30 | pass | 3840x2160 | BGRA8s | 79 | per eye |
| 31 | pass | 3840x2160 | BGRA8 | 1 | per eye |

Other: layers 0+1: 103

