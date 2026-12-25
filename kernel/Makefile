# make [KERNEL=version] [RUSTC=path]	build oled_shift.ko; nothing gets loaded
# make shipped				also keep the Rust object, for packaging
# make test				test the Rust code as a normal program
# make vm				load the module in a virtual machine against a fake amdgpu
KERNEL ?= $(shell uname -r)
RUSTC ?= rustc
KBUILD = $(MAKE) -C /usr/lib/modules/$(KERNEL)/build RUSTC=$(RUSTC)

all: check
	$(KBUILD) M=$(CURDIR) modules

check:
	bash $(CURDIR)/check-driver.sh $(KERNEL)

shipped: all
	cp core.o core.o_shipped

test:
	cd core && cargo test && cargo clippy --all-targets -- -D warnings

vm: all
	$(KBUILD) M=$(CURDIR)/vm modules
	bash $(CURDIR)/vm/run.sh $(KERNEL)

clean:
	$(KBUILD) M=$(CURDIR)/vm clean
	$(KBUILD) M=$(CURDIR) clean
	rm -rf core/target core.o_shipped

.PHONY: all check shipped test vm clean
