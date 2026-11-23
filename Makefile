CC      = gcc
CFLAGS  = -O2 -Wall -Wextra
LIBS    = -lpigpio -lrt -lpthread -lm

all: test_iis2iclx test_scl3400 test_iis3dwb

test_%: test_%.c bt_common.h bt_st.h
	$(CC) $(CFLAGS) -o $@ $< $(LIBS)

clean:
	rm -f test_iis2iclx test_scl3400 test_iis3dwb
