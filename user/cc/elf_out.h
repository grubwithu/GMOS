#ifndef _CC_ELF_OUT_H_
#define _CC_ELF_OUT_H_

#include <elf.h>
#include <lib.h>
#include <mmu.h>

#define EM_RISCV 243
#define CC_TEXT_VADDR 0x00400000U
#define CC_TEXT_FOFF  0x00001000U

/*
 * Write a standalone GMOS RV32 ELF32 executable with two page-aligned PT_LOAD segments:
 *   Segment 0 (RX): .text at vaddr 0x00400000, file offset 0x1000
 *   Segment 1 (RW): .rodata/.data + .bss at vaddr 0x00400000 + ROUND(text_bytes, 4096)
 */
static int cc_write_elf(const char *out_path,
			const uint32_t *code, int code_words,
			const u_char *data, int data_bytes,
			int bss_bytes) {
	u_int text_sz = (u_int)code_words * 4U;
	u_int text_aligned = ROUND(text_sz, BY2PG);
	u_int data_vaddr = CC_TEXT_VADDR + text_aligned;
	u_int data_foff  = CC_TEXT_FOFF + text_aligned;
	u_int data_filesz = (u_int)data_bytes;
	u_int data_memsz  = ROUND((u_int)data_bytes, 4) + (u_int)bss_bytes;

	int has_data_seg = (data_memsz > 0) ? 1 : 0;
	u_int phnum = has_data_seg ? 2 : 1;

	static u_char hdr_page[BY2PG];
	memset(hdr_page, 0, sizeof(hdr_page));

	Elf32_Ehdr *eh = (Elf32_Ehdr *)hdr_page;
	eh->e_ident[0] = ELFMAG0;
	eh->e_ident[1] = ELFMAG1;
	eh->e_ident[2] = ELFMAG2;
	eh->e_ident[3] = ELFMAG3;
	eh->e_ident[4] = 1; /* ELFCLASS32 */
	eh->e_ident[5] = 1; /* ELFDATA2LSB */
	eh->e_ident[6] = 1; /* EV_CURRENT */
	eh->e_type      = 2; /* ET_EXEC */
	eh->e_machine   = EM_RISCV;
	eh->e_version   = 1;
	eh->e_entry     = CC_TEXT_VADDR;
	eh->e_phoff     = sizeof(Elf32_Ehdr);
	eh->e_shoff     = 0;
	eh->e_flags     = 0;
	eh->e_ehsize    = sizeof(Elf32_Ehdr);
	eh->e_phentsize = sizeof(Elf32_Phdr);
	eh->e_phnum     = (Elf32_Half)phnum;

	Elf32_Phdr *ph = (Elf32_Phdr *)(hdr_page + sizeof(Elf32_Ehdr));
	ph[0].p_type   = PT_LOAD;
	ph[0].p_offset = CC_TEXT_FOFF;
	ph[0].p_vaddr  = CC_TEXT_VADDR;
	ph[0].p_paddr  = CC_TEXT_VADDR;
	ph[0].p_filesz = text_sz;
	ph[0].p_memsz  = text_sz;
	ph[0].p_flags  = PF_R | PF_X;
	ph[0].p_align  = BY2PG;

	if (has_data_seg) {
		ph[1].p_type   = PT_LOAD;
		ph[1].p_offset = data_foff;
		ph[1].p_vaddr  = data_vaddr;
		ph[1].p_paddr  = data_vaddr;
		ph[1].p_filesz = data_filesz;
		ph[1].p_memsz  = data_memsz;
		ph[1].p_flags  = PF_R | PF_W;
		ph[1].p_align  = BY2PG;
	}

	int fd = open(out_path, O_RDWR | O_CREAT | O_TRUNC);
	if (fd < 0) {
		printf("cc: cannot create output '%s': %d\n", out_path, fd);
		return fd;
	}

	/* 1. Write 4 KiB header page */
	if (write(fd, hdr_page, BY2PG) != BY2PG) {
		close(fd);
		return -E_NO_DISK;
	}

	/* 2. Write .text at offset 0x1000 */
	if (write(fd, code, text_sz) != (int)text_sz) {
		close(fd);
		return -E_NO_DISK;
	}

	/* 3. Pad to next 4 KiB page and write .data if present */
	if (has_data_seg && data_filesz > 0) {
		u_int pad = text_aligned - text_sz;
		if (pad > 0) {
			static u_char zero_pad[BY2PG];
			memset(zero_pad, 0, pad);
			if (write(fd, zero_pad, pad) != (int)pad) {
				close(fd);
				return -E_NO_DISK;
			}
		}
		if (write(fd, data, data_filesz) != (int)data_filesz) {
			close(fd);
			return -E_NO_DISK;
		}
	}

	close(fd);
	return 0;
}

#endif
