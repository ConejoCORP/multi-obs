/* Rec et live lancés depuis la fenêtre d'OBS (voir rec-guard.cpp). */
#pragma once
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* À appeler dans le fil de l'interface, une fois OBS chargé. Les deux fonctions préviennent Multi OBS. */
void rec_guard_install(void (*ask_record)(void), void (*ask_stream)(void));
void rec_guard_remove(void);
/* Multi OBS le répète chaque seconde ; sans nouvelles de lui, OBS relance ses recs tout seul. */
void rec_guard_set(bool on);
bool rec_guard_installed(void);
/* Live : confirmation avant de le lancer ; caché : pas de bouton de streaming dans cet OBS. Gardé tel quel
 * si Multi OBS se ferme : la confirmation est alors celle d'OBS. */
void live_guard_set(bool confirm, bool hidden);
/* « Lancer le live » cliqué dans Multi OBS. */
void live_guard_confirmed(void);
/* Un live démarre ou s'arrête : le bouton caché réapparaît le temps de pouvoir l'arrêter. */
void live_guard_refresh(void);

#ifdef __cplusplus
}
#endif
