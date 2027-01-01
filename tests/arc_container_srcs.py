"""The parsers of the container formats (docs/ARCHIVE_ROADMAP_2026-11-24.md, phase 5) that src/fs/arc_source.c dispatches to: every harness that
links arc_source.c links these too (one list to extend per format, not one per test)."""

CONTAINERS = ["src/fs/arc_ar.c", "src/fs/arc_cpio_hdr.c", "src/fs/arc_cpio.c", "src/fs/arc_unwrap.c", "src/fs/arc_rpm.c", "src/fs/arc_oci.c", "src/fs/arc_iso_name.c", "src/fs/arc_iso_rr.c", "src/fs/arc_iso.c", "src/fs/arc_7z_hdr.c", "src/fs/arc_7z_dec.c", "src/fs/arc_7z_key.c", "src/fs/arc_7z.c",
              "src/fs/arc_job.c", "src/fs/arc_box.c", "src/fs/isolate.c", "src/fs/proc_stray.c", "src/fs/arc_points.c", "src/fs/arc_cache.c",
              "src/fs/arc_crypt.c", "src/fs/arc_temp.c", "src/core/secret.c", "src/core/crypto_sha1.c", "src/core/aes.c"]
