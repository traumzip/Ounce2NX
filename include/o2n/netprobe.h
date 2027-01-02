#pragma once

/* The network probe (src/runtime/netprobe.c): with the game.ini key
   network_probe = on, a boot test of the shared sessions (o2n/sesspool.h) on
   the console's own network module, over its loopback address. Before game
   entry, while sm is open; everything it opens is closed again. */
void o2n_net_probe(void);
