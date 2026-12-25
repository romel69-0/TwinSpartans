// Which version of the port runs, and where it keeps what our mods use (port.c)
#pragma once
#ifdef __cplusplus
extern "C" {
#endif
int port_version(void);                    // 110, 117; 0: a version of the port that is not known
unsigned port_at(unsigned a);              // an address of v0.1.10 in the version that runs
#ifdef __cplusplus
}
#endif
