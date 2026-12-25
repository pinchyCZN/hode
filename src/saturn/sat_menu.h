/*
 * The pause menu (sat_menu.cpp, docs/saturn_engine.txt 5): X in a level.
 */

#ifndef SAT_MENU_H__
#define SAT_MENU_H__

struct Game;

/* Runs the menu over the shown page until it is closed; the game stays
   where it was meanwhile. Draws in colours 0 and 255, set to black and
   white: the caller gives the game its palette back. */
void satMenuRun(Game *g);

/* Set when the menu ended the run with a jump: the run's progress is
   not saved (sat_main.cpp) */
extern bool g_satMenuJumped;

#endif /* SAT_MENU_H__ */
