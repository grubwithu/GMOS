user_dir    := ../user
tools_dir   := ../tools
INCLUDES    := -I../include -I$(user_dir)/include

include $(user_dir)/include.mk
USERLIB     := $(addprefix $(user_dir)/, $(USERLIB))
USERAPPS    := $(addprefix $(user_dir)/, $(USERAPPS))

FSLIB       := bcache.o ext4.o ide.o
FSIMGFILES  := $(USERAPPS) $(fs-files)

.PRECIOUS: %.b %.b.c
%.x: %.b.c
	$(CC) $(INCLUDES) $(CFLAGS) -c -o $@ $<

%.b.c: %.b
	$(tools_dir)/bintoc -f $< -o $@ -p fs

%.b: %.o $(USERLIB) $(FSLIB)
	$(LD) -o $@ $(LDFLAGS) -T $(user_dir)/user.lds $^

%.o: %.c
	$(CC) $(CFLAGS) $(INCLUDES) -c -o $@ $<

%.o: %.S
	$(CC) $(CFLAGS) $(INCLUDES) -c -o $@ $<

%.o: $(user_dir)/lib.h

.PHONY: all clean image

all: serv.x $(FSLIB)

clean:
	rm -rf *~ *.o *.b.c *.b *.x

image:
	rm -rf ../target/rootfs ../target/fs.img
	mkdir -p ../target/rootfs
	cp -r rootfs/. ../target/rootfs/
	for f in $(FSIMGFILES); do \
		if [ -e "$$f" ]; then cp -r "$$f" ../target/rootfs/; fi; \
	done
	dd if=/dev/zero of=../target/fs.img bs=4096 count=4096 2>/dev/null
	/sbin/mkfs.ext4 -q -F -b 4096 -O extent,^has_journal,^metadata_csum,^64bit -d ../target/rootfs ../target/fs.img
