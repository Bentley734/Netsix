# Netsix dependencies

See the project [license](../LICENSE) and the individual libraries’ notices for licensing terms. The installer links compiled code from the FruitBasket SDK and the PS5 media libraries. The separate FruitBasket host and your Plex server are required at run time.

## Source credits

[Nick’s Works (@hadobedo)](https://github.com/hadobedo) wrote the original networking and cover-art code in [FruityFish, now FruityMusic](https://github.com/hadobedo/FruityMusic). Netsix carries these adaptations forward from Plex Video under the [GNU GPL](../LICENSE).

- [net/net.c](../net/net.c) and [net/net.h](../net/net.h) derive from the FruitBasket HTTP client, adapted for FruityFish and carried forward through [Plexify](https://github.com/Bentley734/Plexify). See the original [implementation](https://github.com/hadobedo/FruityMusic/blob/6d6d48d7ba7c96fd8b6bf7dd3d0db2249dd330ec/src/net/net.c) and [header](https://github.com/hadobedo/FruityMusic/blob/6d6d48d7ba7c96fd8b6bf7dd3d0db2249dd330ec/src/net/net.h).
- [frame.c](../frame.c) adapts the BC7 encoder from [FruityFish’s cover.c](https://github.com/hadobedo/FruityMusic/blob/6d6d48d7ba7c96fd8b6bf7dd3d0db2249dd330ec/src/radio/cover.c) and [Digamma](https://github.com/Bentley734/Digamma). Copyright © 2026 hadobedo. GPL-3.0-or-later.

## Build dependencies

| Component | Use and source |
| --- | --- |
| [FruitBasket 0.2.9](https://github.com/hadobedo/FruitBasket/tree/v0.2.9) | Phone client, layout tools and installer by hadobedo. [SDK license](FruitBasket/LICENSE) |
| [FFmpeg 7.0.1](https://github.com/FFmpeg/FFmpeg/tree/n7.0.1) | Media demuxing, decoding, scaling and resampling. The release uses libavformat 61.1.100, libavcodec 61.3.100, libavutil 59.8.100, libswscale 8.1.100 and libswresample 5.1.100. |
| [x264 0.165.3222](https://code.videolan.org/videolan/x264/-/tree/b35605a) | H.264 support in the static media build, revision r3222 (b35605a) |
| [OpenSSL 3.5.2](https://github.com/openssl/openssl/tree/openssl-3.5.2) | libssl and libcrypto |
| [GNU libiconv 1.17](https://ftp.gnu.org/gnu/libiconv/libiconv-1.17.tar.gz) | Character encoding conversion |
| [XZ Utils 5.4.6](https://github.com/tukaani-project/xz/tree/v5.4.6) | liblzma compression support |
| [bzip2 1.0.8](https://sourceware.org/pub/bzip2/bzip2-1.0.8.tar.gz) | libbz2 compression support |
| [zlib 1.3.2](https://github.com/madler/zlib/tree/v1.3.2) | DEFLATE compression support |

For the exact dependency recipes, upstream source URLs and patches, see [PacBrew v0.41.1](https://github.com/ps5-payload-dev/pacbrew-repo/tree/v0.41.1). The [target development archive](https://github.com/ps5-payload-dev/pacbrew-repo/releases/download/v0.41.1/ps5-payload-dev.tar.gz) used for this release has SHA-256 `e811bc2e4676c5bb7f80a8fe928d2985dce599996a5ca6b54da3e72699287887`.

The license texts are included for [FFmpeg](FFmpeg/LICENSE.md), [x264](x264/COPYING), [OpenSSL](OpenSSL/LICENSE.txt), [libiconv](libiconv/COPYING.LIB), [XZ](xz/COPYING), [bzip2](bzip2/LICENSE) and [zlib](zlib/LICENSE).

For the archive names and link order, see [build_ps5.py](../build_ps5.py). Supply the PS5 target libraries under `homebrew/lib/` and their headers under `homebrew/include/`. The repository contains the application source and assets. It does not include the development toolchain.
