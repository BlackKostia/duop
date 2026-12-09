/* src/fs/preview_elf.c - the section tables of an ELF64 file for the F9 preview's inspector (freestanding C23).
 *
 * The preview reader hands the inspector only the head of a file (PREVIEW_BUF_SIZE bytes), while a linked binary keeps
 * its section header table at the end. pv_elf_sections reads that table and the section-name string table with bounded
 * positioned reads wherever they lie: no offset or size is trusted beyond the file size, at most
 * PV_ELF_SHDR_CAP + PV_ELF_STR_CAP + 128 bytes are read, and a file cut short yields the headers and names it still holds. */
#include "duop_pal.h"
#include "duop_preview.h"
#include "duop_sys.h"

#define PVE_MAGIC 0x464c457fu          /* "\x7fELF" */

/* up to want bytes at off: the count read (short when the file ends first), or -errno */
static intptr_t pve_pread(int fd, uint8_t *buf, uint64_t want, uint64_t off)
{
    intptr_t r = os_lseek(fd, (int64_t)off, 0);
    if (r != (intptr_t)off) return r < 0 ? r : -EIO;
    uint64_t got = 0;
    while (got < want) {
        intptr_t n = sys_read_retry(fd, buf + got, want - got);
        if (n < 0) return n;
        if (n == 0) break;                                   /* the file shrank since fstat */
        got += (uint64_t)n;
    }
    return (intptr_t)got;
}

/* the table and names of the ELF64 header eh in a file of fsize bytes: 0, or -errno */
static intptr_t pve_tables(int fd, uint64_t fsize, const uint8_t *eh, PvElfSections *out)
{
    uint64_t shoff = load_le64(eh + 40);
    uint32_t shnum = load_le16(eh + 60);
    uint32_t sidx = load_le16(eh + 62);
    if (shoff == 0 || shnum == 0 || sidx >= shnum || shoff >= fsize) return -EINVAL;
    uint8_t sh[64] = {};
    intptr_t r = pve_pread(fd, sh, 64, shoff + (uint64_t)sidx * 64);   /* shoff < fsize: no wrap */
    if (r != 64) return r < 0 ? r : -EINVAL;                 /* the name table's own header is cut off */
    uint64_t str_off = load_le64(sh + 24);
    uint64_t str_sz = load_le64(sh + 32);
    if (str_off >= fsize) return -EINVAL;

    uint64_t avail = (fsize - shoff) / 64;                   /* whole headers inside the file */
    uint64_t n = shnum < avail ? shnum : avail;
    if (n > PV_ELF_SHDR_CAP / 64) n = PV_ELF_SHDR_CAP / 64;
    uint64_t sl = str_sz < fsize - str_off ? str_sz : fsize - str_off;
    if (sl > PV_ELF_STR_CAP) sl = PV_ELF_STR_CAP;
    uint8_t *mem = mem_alloc((size_t)(n * 64 + sl + 1));     /* + 1: never a zero-byte request */
    if (!mem) return -ENOMEM;
    intptr_t got = pve_pread(fd, mem, n * 64, shoff);
    intptr_t sgot = got < 0 ? got : pve_pread(fd, mem + n * 64, sl, str_off);
    if (sgot < 0) {
        mem_free(mem);
        return sgot;
    }
    out->mem = mem;
    out->n = (uint32_t)((uint64_t)got / 64);
    out->str = mem + n * 64;
    out->str_len = (uint64_t)sgot;
    return 0;
}

intptr_t pv_elf_sections(const char *path, PvElfSections *out)
{
    *out = (PvElfSections){};
    intptr_t fd = os_openat(AT_FDCWD, path, O_RDONLY | O_NONBLOCK | O_CLOEXEC, 0);   /* a FIFO cannot hang the UI */
    if (fd < 0) return fd;
    FileStat st;
    intptr_t r = os_fstat((int)fd, &st);
    if (r >= 0 && ((st.mode & S_IFMT) != S_IFREG || st.size < 64)) r = -EINVAL;
    uint8_t eh[64];
    if (r >= 0) {
        intptr_t got = pve_pread((int)fd, eh, 64, 0);
        if (got != 64 || load_le32(eh) != PVE_MAGIC || eh[4] != 2) r = got < 0 ? got : -EINVAL;
    }
    if (r >= 0) r = pve_tables((int)fd, (uint64_t)st.size, eh, out);
    (void)os_close((int)fd);
    return r;
}
