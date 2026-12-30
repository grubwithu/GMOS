lab-ge = $(shell [ "$$(echo $(lab)_ | cut -f1 -d_)" -ge $(1) ] && echo true)

INITAPPS             := tltest.x fktest.x pingpong.x

USERLIB              := entry.o \
			syscall_wrap.o \
			debugf.o \
			libos.o \
			fork.o \
			syscall_lib.o \
			ipc.o

ifeq ($(call lab-ge,5), true)
	INITAPPS     += devtst.x fstest.x
	USERLIB      += fd.o \
			pageref.o \
			file.o \
			fsipc.o \
			console.o \
			fprintf.o

endif

ifeq ($(call lab-ge,6), true)
	INITAPPS     += icode.x \
			testpipe.x \
			testpiperace.x \
			testptelibrary.x

	USERLIB      += wait.o spawn.o pipe.o malloc.o path.o readline.o sock.o
	USERAPPS     := num.b  \
			echo.b \
			halt.b \
			ls.b \
			sh.b  \
			cat.b \
			ps.b \
			free.b \
			mkdir.b \
			rm.b \
			touch.b \
			cp.b \
			mv.b \
			head.b \
			wc.b \
			grep.b \
			cc.b \
			ifconfig.b \
			ping.b \
			dns.b \
			httpget.b \
			httpd.b \
			testnet.b \
			testmalloc.b \
			testext4.b \
			testcc.b \
			testpipe.b \
			testpiperace.b \
			testptelibrary.b \
			testarg.b \
			testbss.b \
			testfdsharing.b \
			pingpong.b \
			testsmp.b \
			init.b
endif

USERLIB := $(addprefix lib/, $(USERLIB)) $(wildcard ../lib/*.o)
