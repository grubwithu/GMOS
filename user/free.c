#include <lib.h>
#include <mmu.h>

int main(void) {
	u_int total_pages = (PHY_MEM_END - PHY_MEM_BEGIN) / BY2PG;
	u_int free_pages = 0;
	u_int used_pages = 0;

	for (u_int i = 0; i < total_pages; i++) {
		if (pages[i].pp_ref == 0) {
			free_pages++;
		} else {
			used_pages++;
		}
	}

	u_int page_kib = BY2PG / 1024;
	printf("              total        used        free\n");
	printf("Mem (KiB): %8u    %8u    %8u\n",
	       total_pages * page_kib, used_pages * page_kib, free_pages * page_kib);
	printf("Pages:     %8u    %8u    %8u\n",
	       total_pages, used_pages, free_pages);
	return 0;
}
