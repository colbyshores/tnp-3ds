# Provenance: original.
CC      ?= cc
CSTD    := -std=c11
WARN    := -Wall -Wextra -Wno-unused-parameter
ENGINE  := ../..
CPPFLAGS := $(CSTD) $(WARN) -I$(ENGINE)
LDLIBS   := -lm
BINS := huffman_test sizebuf_test transport_test reliable_test entity_delta_test stat_test stat_live_test stat_write_test dispatch_test net_effects_test net_live_test net_recv_test net_peer_test udp_transport_test net_udp_swap_test demo_test
# Recordings to decode in full, e.g. DEMOS="/path/TC/DEMO1.DEM /path/TC/DEMO2.DEM"
DEMOS ?=
.PHONY: all test clean
all: $(BINS)
huffman_test: huffman_test.c ../huffman.c ../huffman.h
	$(CC) $(CPPFLAGS) huffman_test.c ../huffman.c $(LDLIBS) -o $@
sizebuf_test: sizebuf_test.c ../sizebuf.c ../sizebuf.h
	$(CC) $(CPPFLAGS) sizebuf_test.c ../sizebuf.c $(LDLIBS) -o $@
transport_test: transport_test.c ../transport.c ../transport.h
	$(CC) $(CPPFLAGS) transport_test.c ../transport.c $(LDLIBS) -o $@
reliable_test: reliable_test.c ../reliable.c ../reliable.h ../sizebuf.c ../transport.c
	$(CC) $(CPPFLAGS) reliable_test.c ../reliable.c ../sizebuf.c ../transport.c $(LDLIBS) -o $@
entity_delta_test: entity_delta_test.c ../entity_delta.c ../entity_delta.h ../sizebuf.c ../../entity/entity.c
	$(CC) $(CPPFLAGS) -I../../entity -I../../zone -I../../map entity_delta_test.c ../entity_delta.c ../sizebuf.c ../../entity/entity.c $(LDLIBS) -o $@
stat_test: stat_test.c ../stat.c ../stat.h ../sizebuf.c
	$(CC) $(CPPFLAGS) stat_test.c ../stat.c ../sizebuf.c $(LDLIBS) -o $@
stat_live_test: stat_live_test.c ../stat_live.c ../stat_live.h ../stat.c ../stat.h ../sizebuf.c ../../entity/entity.c
	$(CC) $(CPPFLAGS) -I../../entity -I../../zone -I../../map stat_live_test.c ../stat_live.c ../stat.c ../sizebuf.c ../../entity/entity.c $(LDLIBS) -o $@
stat_write_test: stat_write_test.c ../stat_write.c ../stat_write.h ../stat_live.c ../stat.c ../dispatch.c ../entity_delta.c ../net_live.c ../net_recv.c ../transport.c ../sizebuf.c ../../entity/entity.c
	$(CC) $(CPPFLAGS) -I../../entity -I../../zone -I../../map stat_write_test.c ../stat_write.c ../stat_live.c ../stat.c ../dispatch.c ../entity_delta.c ../net_live.c ../net_recv.c ../transport.c ../sizebuf.c ../../entity/entity.c $(LDLIBS) -o $@
dispatch_test: dispatch_test.c ../dispatch.c ../dispatch.h ../stat.c ../entity_delta.c ../sizebuf.c ../../entity/entity.c
	$(CC) $(CPPFLAGS) -I../../entity -I../../zone -I../../map dispatch_test.c ../dispatch.c ../stat.c ../entity_delta.c ../sizebuf.c ../../entity/entity.c $(LDLIBS) -o $@
net_effects_test: net_effects_test.c ../net_effects.c ../net_effects.h ../dispatch.c ../dispatch.h ../stat.c ../entity_delta.c ../sizebuf.c ../../entity/entity.c
	$(CC) $(CPPFLAGS) -I../../entity -I../../zone -I../../map net_effects_test.c ../net_effects.c ../dispatch.c ../stat.c ../entity_delta.c ../sizebuf.c ../../entity/entity.c $(LDLIBS) -o $@
net_live_test: net_live_test.c ../net_live.c ../net_live.h ../net_recv.c ../dispatch.c ../dispatch.h ../stat.c ../entity_delta.c ../sizebuf.c ../transport.c ../../entity/entity.c
	$(CC) $(CPPFLAGS) -I../../entity -I../../zone -I../../map net_live_test.c ../net_live.c ../net_recv.c ../dispatch.c ../stat.c ../entity_delta.c ../sizebuf.c ../transport.c ../../entity/entity.c $(LDLIBS) -o $@
net_recv_test: net_recv_test.c ../net_recv.c ../net_recv.h
	$(CC) $(CPPFLAGS) net_recv_test.c ../net_recv.c $(LDLIBS) -o $@
net_peer_test: net_peer_test.c ../net_peer.c ../net_peer.h ../net_recv.c ../net_live.c ../dispatch.c ../stat.c ../entity_delta.c ../reliable.c ../sizebuf.c ../transport.c ../../entity/entity.c
	$(CC) $(CPPFLAGS) -I../../entity -I../../zone -I../../map net_peer_test.c ../net_peer.c ../net_recv.c ../net_live.c ../dispatch.c ../stat.c ../entity_delta.c ../reliable.c ../sizebuf.c ../transport.c ../../entity/entity.c $(LDLIBS) -o $@
# UDP driver test: links the engine driver against the PAL UDP seam (pal_udp.c)
# directly, so it needs the PAL include path but not libpal.a / SDL.
udp_transport_test: udp_transport_test.c ../udp_transport.c ../udp_transport.h ../../../pal/desktop/pal_udp.c ../../../pal/pal.h
	$(CC) $(CPPFLAGS) -I../../../pal udp_transport_test.c ../udp_transport.c ../../../pal/desktop/pal_udp.c $(LDLIBS) -o $@
# Swap-contract test: NetLive + NetUdp + NetLoopback, so it needs the live/dispatch
# link set plus the UDP driver and the PAL UDP seam (pal_udp.c).
net_udp_swap_test: net_udp_swap_test.c ../net_live.c ../net_live.h ../net_recv.c ../dispatch.c ../dispatch.h ../stat.c ../entity_delta.c ../sizebuf.c ../transport.c ../udp_transport.c ../udp_transport.h ../../entity/entity.c ../../../pal/desktop/pal_udp.c ../../../pal/pal.h
	$(CC) $(CPPFLAGS) -I../../../pal -I../../entity -I../../zone -I../../map net_udp_swap_test.c ../net_live.c ../net_recv.c ../dispatch.c ../stat.c ../entity_delta.c ../sizebuf.c ../transport.c ../udp_transport.c ../../entity/entity.c ../../../pal/desktop/pal_udp.c $(LDLIBS) -o $@
demo_test: demo_test.c ../demo.c ../demo.h ../dispatch.c ../dispatch.h ../stat.c ../entity_delta.c ../sizebuf.c ../../entity/entity.c
	$(CC) $(CPPFLAGS) -I../../entity -I../../zone -I../../map demo_test.c ../demo.c ../dispatch.c ../stat.c ../entity_delta.c ../sizebuf.c ../../entity/entity.c $(LDLIBS) -o $@
test: $(BINS)
	@./huffman_test
	@echo
	@./sizebuf_test
	@echo
	@./transport_test
	@echo
	@./reliable_test
	@echo
	@./entity_delta_test
	@echo
	@./stat_test
	@echo
	@./stat_live_test
	@echo
	@./stat_write_test
	@echo
	@./dispatch_test
	@echo
	@./net_effects_test
	@echo
	@./net_live_test
	@echo
	@./net_recv_test
	@echo
	@./net_peer_test
	@echo
	@./udp_transport_test
	@echo
	@./net_udp_swap_test
	@echo
	@./demo_test $(DEMOS)
clean:
	rm -f $(BINS)
