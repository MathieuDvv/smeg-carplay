# Third-party code

Only the files that the module needs are here. Each project keeps its own licence file.

| Folder | Project | Version | Changes |
| --- | --- | --- | --- |
| `libavc` | [ittiam-systems/libavc](https://github.com/ittiam-systems/libavc), Apache-2.0 | commit `8041d29227f769ec4af5db286878ee12baa9057e` | Four files, see below |
| `lwip` | [lwip-tcpip/lwip](https://github.com/lwip-tcpip/lwip), BSD | 2.2.1, commit `77dcd25a72509eb83f72b033d219b1d40cd8eb95` | None |
| `monocypher` | [LoupVaillant/Monocypher](https://github.com/LoupVaillant/Monocypher), BSD or CC0 | 4.0.2 | None |

## Changes to libavc

Each changed file starts with a notice. The aim is the same everywhere: less memory traffic on a small PowerPC.

| File | Change |
| --- | --- |
| `common/ih264_inter_pred_filters.c` | Chroma prediction has separate paths for no motion, and for motion in only one direction |
| `decoder/ih264d_format_conv.c` | Hands out the decoder's own picture instead of copying it |
| `decoder/ih264d_parse_slice.c` | Keeps a map of the macroblocks that may have changed since the last reference picture |
| `decoder/ih264d_process_pslice.c` | A skipped macroblock without motion is not copied when the buffer already holds the same pixels |

The glue is in `src/avcport`. The build uses only the generic C functions, no assembler.
