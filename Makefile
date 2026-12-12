CXX ?= g++
CXXFLAGS ?= -std=c++20 -O2 -Wall -Wextra -Wpedantic -Iinclude -Iebpf

CORE_SRCS := src/correlator.cpp src/perfetto_exporter.cpp src/ebpf_collector.cpp src/cupti_collector.cpp src/workload_sim.cpp

.PHONY: all test clean ebpf

all: gputrace

gputrace: $(CORE_SRCS) src/main.cpp
	$(CXX) $(CXXFLAGS) $(CORE_SRCS) src/main.cpp -o gputrace

test: $(CORE_SRCS) tests/test_gputrace.cpp
	$(CXX) $(CXXFLAGS) $(CORE_SRCS) tests/test_gputrace.cpp -o test_gputrace
	./test_gputrace

# Compile CO-RE eBPF object on Linux (requires clang, bpftool, and kernel BTF)
ebpf:
	bpftool btf dump file /sys/kernel/btf/vmlinux format c > ebpf/vmlinux.h
	clang -g -O2 -target bpf -D__BPF__ -Iebpf -c ebpf/gputrace.bpf.c -o ebpf/gputrace.bpf.o
	bpftool gen skeleton ebpf/gputrace.bpf.o > ebpf/gputrace.skel.h

clean:
	rm -f gputrace gputrace.exe test_gputrace test_gputrace.exe ebpf/gputrace.bpf.o ebpf/gputrace.skel.h
