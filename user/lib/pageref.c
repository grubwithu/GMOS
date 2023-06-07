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

	return pages[PPN(pte)].pp_ref;
}
