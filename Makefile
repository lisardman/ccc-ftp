# Cross compile with bebbo's/AmigaDev's m68k-amigaos-gcc, which includes the
# NDK 3.2 and AmiSSL SDK headers.  With Docker:
#   docker run --rm -v $PWD:/w -w /w amigadev/crosstools:m68k-amigaos make
CC = m68k-amigaos-gcc
CFLAGS = -Os -m68000 -noixemul -fomit-frame-pointer -Wall -Wno-pointer-sign \
	 -finput-charset=UTF-8 -fexec-charset=ISO-8859-1
OBJS = $(addprefix obj/,main.o gui.o sites.o ftp.o net.o tls5.o tls6.o xfer.o local.o util.o)

CCC-FTP: $(OBJS)
	$(CC) -noixemul -m68000 -s -o $@ $(OBJS)
	ls -l $@
# The compiler brings the AmiSSL 6 headers; sdk5/include is the one from the
# AmiSSL 5.27 SDK (github.com/jens-maus/amissl/releases)
obj/tls6.o: src/tls.c src/ccc.h src/strings.h
	@mkdir -p obj
	$(CC) $(CFLAGS) -DSSLGEN=6 -c -o $@ $<
obj/tls5.o: src/tls.c src/ccc.h src/strings.h
	@mkdir -p obj
	$(CC) $(CFLAGS) -DSSLGEN=5 -Isdk5/include -c -o $@ $<
obj/%.o: src/%.c src/ccc.h src/strings.h
	@mkdir -p obj
	$(CC) $(CFLAGS) -c -o $@ $<
clean:
	rm -rf obj CCC-FTP
.PHONY: clean
