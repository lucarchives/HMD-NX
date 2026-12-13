#pragma once
/* nx_cores.c: spreads threads over cores 0-2 (game thread alone on core 0). */
void nx_cores_pin_game(void);
