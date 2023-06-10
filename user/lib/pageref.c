#include <lib.h>

int pageref(void *v) {
	u_int pte;

	// if (!(vpd[PDX(v)] & PTE_V)) {
	if (!(syscall_get_page_directory_entry(v) & PTE_V)) {
		return 0;
	}

	//pte = vpt[VPN(v)];

	//if (!(pte & PTE_V)) {
	if (syscall_get_page_table_entry(v, &pte) == -E_INVAL) {
		return 0;
	}
	u_int phy_addr = ((pte << 2) & ~0x80000000UL) >> 12;
	return pages[phy_addr].pp_ref;
}
