#pragma once
/* The animals of the Japanese release in the US version ([general] animal_reactions); see animals.c. */
void animals_install(int on);   /* US version only */
void animals_frame(void);       /* once per game frame, before the hit checks (lockon.c's hook) */
