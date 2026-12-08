"""Mutants of the .7z reader for tests/test_c_arc_7z.py: (name, file, old text, new text)."""

A, H, D = "src/fs/arc_7z.c", "src/fs/arc_7z_hdr.c", "src/fs/arc_7z_dec.c"
MUTANTS = [
    # the header
    ("number width", H, "if (!(first & mask)) return v | ((uint64_t)(first & (mask - 1)) << (8 * i));", "if (!(first & mask)) return v | (uint64_t)(first & (mask - 1));"),
    ("bit order", H, "out[i] = (b >> (7 - (i & 7))) & 1;", "out[i] = (b >> (i & 7)) & 1;"),
    ("all defined", H, "if (all_byte && byte(c)) {", "if (false) {"),
    ("sub sizes", H, "uint64_t v = stored ? sz_number(c) : 0;", "uint64_t v = 0;\n            (void)stored;"),
    ("folder crc", H, "bool own = f->n_sub == 1 && f->has_crc;", "bool own = false;"),
    ("num unpack", H, "s->folders[i].n_sub = (uint32_t)n;", "s->folders[i].n_sub = 1;"),
    ("empty file", H, "if (type == K_EMPTY_FILE && v[e]) s->files[i].empty = true;", ""),
    ("anti flag", H, "if (type == K_ANTI && v[e]) s->files[i].anti = true;", ""),
    ("surrogate pair", H, "u = 0x10000 + ((u - 0xD800) << 10) + (lo - 0xDC00);", "u = 0xFFFD + 0 * lo;"),
    ("lone surrogate", H, "            } else if (u >= 0xD800 && u < 0xE000) {\n                u = 0xFFFD;", "            } else if (false) {\n                u = 0xFFFD;"),
    ("mtime", H, "            s->files[i].has_mtime = true;", ""),
    ("attributes", H, "            s->files[i].has_attrib = true;", ""),
    ("bind pairs", H, "    f->n_binds = f->n_out - 1;", "    f->n_binds = 0;"),
    ("packed stream", H, "            if (!bound_in[i]) f->packed[0] = i;", ""),
    ("dir from empty", H, "            f->dir = !f->empty && !f->anti;", "            f->dir = !f->anti;"),
    # the folders
    ("bcj id", D, "    case ID_BCJ_X86: return 0x04;", "    case ID_BCJ_X86: return 0x05;"),
    ("delta id", D, "    case ID_DELTA: return 0x03;", "    case ID_DELTA: return 0x04;"),
    ("arm64 id", D, "    case ID_ARM64: return 0x0A;", "    case ID_ARM64: return 0x07;"),
    ("aes", D, "        if (f->coders[i].id == ID_AES) return -EACCES;", ""),
    # not listed, equivalent: the one-in-one-out check of chain() - a coder with more streams always comes with more than one pack stream,
    # which the next check refuses with the same -EOPNOTSUPP
    ("filters flushed", D, "    if (!rc && o.flt) rc = xzf_finish(&o);", ""),
    ("deflate64", D, "k->id == ID_DEFLATE64 ? INFLATE_DEFLATE64 : 0", "0"),
    ("lzma props", D, "return lzma1_decode(k->props[0], load_le32(k->props + 1),", "return lzma1_decode(0x5D, load_le32(k->props + 1),"),
    ("ppmd unsupported", D, "    if (!is_codec(f->coders[ch.coder[ch.n - 1]].id)) return -EOPNOTSUPP;", ""),
    # the archive
    ("unix mode", A, "    bool has_unix = f->has_attrib && (f->attrib & 0x8000);", "    bool has_unix = false;"),
    ("read only", A, "f->has_attrib && (f->attrib & 1) ? 0444", "false ? 0444"),
    ("filetime", A, "return ft ? (int64_t)(ft / 10000000u) - FT_UNIX_DIFF : 0;", "return ft ? (int64_t)(ft / 10000000u) : 0;"),
    ("symlink", A, "} else if (type == 0120000 && f->size < 4096", "} else if (false && f->size < 4096"),
    ("crc flag", A, "        pr.flags |= f->has_crc ? ARC_F_CRC : 0;", ""),
    ("encrypted", A, "            pr.flags |= ARC_F_ENCRYPTED;", ""),
    ("anti skipped", A, "        if (f->anti) continue;", ""),
    ("special", A, "    if (type && type != 0100000 && type != 0040000 && type != 0120000) pr.flags |= ARC_F_SPECIAL;", ""),
    ("start crc", A, " && load_le32(h + 8) == ~crc32_update(0xFFFFFFFFu, h + 12, 20)", ""),
    ("next crc", A, "    if (~crc32_update(0xFFFFFFFFu, h, (size_t)size) != load_le32(a + 28)) return -EBADMSG;", ""),
    ("encoded id", A, "        if (id != 0x17) return -EINVAL;", "        if (id != 0x18) return -EINVAL;"),
    ("unsupported decoded", A, "        if (sz_folder_support(f)) continue;", ""),
    ("offset in folder", A, "            in_folder += f->size;", ""),
    ("unsupported base", A, "                if (fi) base += support ? 0 : sz_folder_size(&s.folders[fi - 1]);", "                if (fi) base += sz_folder_size(&s.folders[fi - 1]);"),
]
