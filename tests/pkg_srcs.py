"""The modules src/fs/pkg_manager.c needs to open and unpack a package (src/fs/pkg_unpack.c on the archive engine): one list for every
harness that links the package manager."""

from arc_container_srcs import CONTAINERS

PKG_ENGINE = ["src/fs/pkg_unpack.c", "src/fs/arc_detect.c", "src/fs/arc_source.c", "src/fs/arc_extract.c", "src/fs/arc_index.c", "src/fs/arc_tar.c",
              "src/fs/arc_zip.c", "src/fs/gzip_dec.c", "src/fs/inflate_stream.c", "src/fs/inflate.c", "src/fs/zstd_dec.c", "src/fs/zstd_fse.c",
              "src/fs/zstd_huf.c", "src/fs/zstd_seq.c", "src/core/hash_xxh.c", "src/fs/xz_dec.c", "src/fs/xz_filter.c", "src/fs/lzma_alone.c",
              "src/fs/lzma2_dec.c", "src/fs/lzma_dec.c", "src/core/hash_crc64.c", "src/fs/bzip2_dec.c", *CONTAINERS]
