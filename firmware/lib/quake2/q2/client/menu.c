/*
Copyright (C) 1997-2001 Id Software, Inc.

This program is free software; you can redistribute it and/or
modify it under the terms of the GNU General Public License
as published by the Free Software Foundation; either version 2
of the License, or (at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  

See the GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program; if not, write to the Free Software
Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA  02111-1307, USA.

*/
// Recon: the menus a Recon needs, on its 147 rows: those for a keyboard, a mouse and the internet are gone, the
// matches' are quake_match.c's. They are worked with two buttons or a finger (M_Pad).

#include <ctype.h>
#include "client.h"
#include "../client/qmenu.h"
#include "../../quake_int.h"

static int	m_main_cursor;

#define NUM_CURSOR_FRAMES 15

static char *menu_in_sound		= "misc/menu1.wav";
static char *menu_move_sound	= "misc/menu2.wav";
static char *menu_out_sound		= "misc/menu3.wav";

void M_Menu_Main_f (void);
	void M_Menu_Game_f (void);
		void M_Menu_LoadGame_f (void);
		void M_Menu_SaveGame_f (void);
		void M_Menu_Credits_f( void );
	void M_Menu_Multiplayer_f( void );		// quake_match.c
	void M_Menu_Options_f (void);
	void M_Menu_Quit_f (void);

static qboolean	m_entersound;	// play after drawing a frame, so caching
								// won't disrupt the sound

static void	(*m_drawfunc) (void);
static const char *(*m_keyfunc) (int key);

//=============================================================================
/* Support Routines */

#define	MAX_MENU_DEPTH	8


typedef struct
{
	void	(*draw) (void);
	const char *(*key) (int k);
} menulayer_t;

menulayer_t	m_layers[MAX_MENU_DEPTH];
int		m_menudepth;

void M_Banner( char *name )
{
	int w, h;

	re.DrawGetPicSize (&w, &h, name );
	re.DrawPic( viddef.width / 2 - w / 2, 0, name );
	menu_top = h + 2;		// what is under it has the rest of the glass (Menu_Draw)
}

void M_PushMenu ( void (*draw) (void), const char *(*key) (int k) )
{
	int		i;

	if (Cvar_VariableValue ("maxclients") == 1 
		&& Com_ServerState ())
		Cvar_Set ("paused", "1");

	// if this menu is already present, drop back to that level
	// to avoid stacking menus by hotkeys
	for (i=0 ; i<m_menudepth ; i++)
		if (m_layers[i].draw == draw &&
			m_layers[i].key == key)
		{
			m_menudepth = i;
		}

	if (i == m_menudepth)
	{
		if (m_menudepth >= MAX_MENU_DEPTH)
			Com_Error (ERR_FATAL, "M_PushMenu: MAX_MENU_DEPTH");
		m_layers[m_menudepth].draw = m_drawfunc;
		m_layers[m_menudepth].key = m_keyfunc;
		m_menudepth++;
	}

	m_drawfunc = draw;
	m_keyfunc = key;

	m_entersound = true;

	cls.key_dest = key_menu;
}

void M_ForceMenuOff (void)
{
	m_drawfunc = 0;
	m_keyfunc = 0;
	cls.key_dest = key_game;
	m_menudepth = 0;
	Key_ClearStates ();
	Cvar_Set ("paused", "0");
}

void M_PopMenu (void)
{
	S_StartLocalSound( menu_out_sound );
	if (m_menudepth < 1)
		Com_Error (ERR_FATAL, "M_PopMenu: depth < 1");
	m_menudepth--;

	m_drawfunc = m_layers[m_menudepth].draw;
	m_keyfunc = m_layers[m_menudepth].key;

	if (!m_menudepth)
		M_ForceMenuOff ();
}


const char *Default_MenuKey( menuframework_s *m, int key )
{
	const char *sound = NULL;

	switch ( key )
	{
	case K_ESCAPE:
		M_PopMenu();
		return NULL;
	case K_UPARROW:
		m->cursor--;
		Menu_AdjustCursor( m, -1 );
		sound = menu_move_sound;
		break;
	case K_DOWNARROW:
		m->cursor++;
		Menu_AdjustCursor( m, 1 );
		sound = menu_move_sound;
		break;
	case K_LEFTARROW:
		Menu_SlideItem( m, -1 );
		sound = menu_move_sound;
		break;
	case K_RIGHTARROW:
		Menu_SlideItem( m, 1 );
		sound = menu_move_sound;
		break;
	case K_ENTER:
		Menu_SelectItem( m );
		sound = menu_move_sound;
		break;
	}

	return sound;
}

//=============================================================================

/*
================
M_DrawCharacter

Draws one solid graphics character
cx and cy are in 320*240 coordinates, and will be centered on
higher res screens.
================
*/
void M_DrawCharacter (int cx, int cy, int num)
{
	re.DrawChar ( cx + ((viddef.width - 320)>>1), cy + ((viddef.height - 240)>>1), num);
}

void M_Print (int cx, int cy, char *str)
{
	while (*str)
	{
		M_DrawCharacter (cx, cy, (*str)+128);
		str++;
		cx += 8;
	}
}

void M_PrintWhite (int cx, int cy, char *str)
{
	while (*str)
	{
		M_DrawCharacter (cx, cy, *str);
		str++;
		cx += 8;
	}
}

void M_DrawPic (int x, int y, char *pic)
{
	re.DrawPic (x + ((viddef.width - 320)>>1), y + ((viddef.height - 240)>>1), pic);
}


/*
=======================================================================

MAIN MENU

=======================================================================
*/
#define	MAIN_ITEMS	4
#define MAIN_ROW	36

static void M_Main_Draw (void)
{
	static char *names[MAIN_ITEMS] =
	{
		"m_main_game",
		"m_main_multiplayer",
		"m_main_options",
		"m_main_quit",
	};
	int		i, w, h;
	char	name[32];

	for ( i = 0; i < MAIN_ITEMS; i++ )
	{
		Com_sprintf( name, sizeof(name), "%s%s", names[i], i == m_main_cursor ? "_sel" : "" );
		re.DrawPic( 92, 4 + i * MAIN_ROW, name );
	}
	Com_sprintf( name, sizeof(name), "m_cursor%d", (int)(cls.realtime / 100)%NUM_CURSOR_FRAMES );
	re.DrawPic( 66, 5 + m_main_cursor * MAIN_ROW, name );

	re.DrawGetPicSize( &w, &h, "m_main_plaque" );
	re.DrawPic( 22, ( viddef.height - h ) / 2, "m_main_plaque" );
}

static const char *M_Main_Key (int key)
{
	switch (key)
	{
	case K_ESCAPE:
		M_PopMenu ();
		break;

	case K_DOWNARROW:
		if (++m_main_cursor >= MAIN_ITEMS)
			m_main_cursor = 0;
		return menu_move_sound;

	case K_UPARROW:
		if (--m_main_cursor < 0)
			m_main_cursor = MAIN_ITEMS - 1;
		return menu_move_sound;

	case K_ENTER:
		m_entersound = true;

		switch (m_main_cursor)
		{
		case 0:
			M_Menu_Game_f ();
			break;

		case 1:
			M_Menu_Multiplayer_f();
			break;

		case 2:
			M_Menu_Options_f ();
			break;

		case 3:
			M_Menu_Quit_f ();
			break;
		}
	}

	return NULL;
}

void M_Menu_Main_f (void)
{
	M_PushMenu (M_Main_Draw, M_Main_Key);
}

/*
=======================================================================

OPTIONS MENU

=======================================================================
*/
static menuframework_s	s_options_menu;
static menuslider_s		s_volume_slider, s_light_slider, s_tilt_slider;
static menulist_s		s_crosshair_box, s_hand_box, s_aim_box;
static menuaction_s		s_defaults_action;

static void Options_Show( void )
{
	s_volume_slider.curvalue = Cvar_VariableValue( "s_volume" ) * 10;
	s_light_slider.curvalue = Cvar_VariableValue( "rb_light" );
	s_tilt_slider.curvalue = Cvar_VariableValue( "rb_tilt" );
	s_crosshair_box.curvalue = (int)Cvar_VariableValue( "crosshair" ) & 3;
	s_hand_box.curvalue = (int)Cvar_VariableValue( "hand" ) % 3;
	s_aim_box.curvalue = Cvar_VariableValue( "rb_aim" ) != 0;
}

static void Options_Set( void *unused )
{
	Cvar_SetValue( "s_volume", s_volume_slider.curvalue / 10 );
	Cvar_SetValue( "rb_light", s_light_slider.curvalue );
	Cvar_SetValue( "rb_tilt", s_tilt_slider.curvalue );
	Cvar_SetValue( "crosshair", s_crosshair_box.curvalue );
	Cvar_SetValue( "hand", s_hand_box.curvalue );
	Cvar_SetValue( "rb_aim", s_aim_box.curvalue );
}

static void Options_Defaults( void *unused )
{
	Cvar_Set( "s_volume", Q2_VOLUME );
	Cvar_Set( "rb_light", Q2_LIGHT );
	Cvar_Set( "rb_tilt", "5" );
	Cvar_Set( "crosshair", "1" );
	Cvar_Set( "hand", "0" );
	Cvar_Set( "rb_aim", "1" );
	Options_Show();
}

static void Slider( menuslider_s *s, int row, char *name, int most )
{
	s->generic.type = MTYPE_SLIDER;
	s->generic.y = row * 10;
	s->generic.name = name;
	s->generic.callback = Options_Set;
	s->minvalue = 0;
	s->maxvalue = most;
	Menu_AddItem( &s_options_menu, s );
}

static void Box( menulist_s *s, int row, char *name, const char **items )
{
	s->generic.type = MTYPE_SPINCONTROL;
	s->generic.y = row * 10;
	s->generic.name = name;
	s->generic.callback = Options_Set;
	s->itemnames = items;
	Menu_AddItem( &s_options_menu, s );
}

static void Options_MenuDraw (void)
{
	M_Banner( "m_banner_options" );
	Menu_AdjustCursor( &s_options_menu, 1 );
	Menu_Draw( &s_options_menu );
}

static const char *Options_MenuKey( int key )
{
	return Default_MenuKey( &s_options_menu, key );
}

void M_Menu_Options_f (void)
{
	static const char *crosshair_names[] = { "none", "cross", "dot", "angle", 0 };
	static const char *hand_names[] = { "right", "left", "center", 0 };
	static const char *aim_names[] = { "off", "on", 0 };

	s_options_menu.x = viddef.width / 2;
	s_options_menu.nitems = 0;

	Slider( &s_volume_slider, 0, "effects volume", 10 );
	Slider( &s_light_slider, 1, "brightness", 6 );
	Slider( &s_tilt_slider, 2, "tilt speed", 9 );
	Box( &s_crosshair_box, 3, "crosshair", crosshair_names );
	Box( &s_hand_box, 4, "weapon hand", hand_names );
	Box( &s_aim_box, 5, "aims up and down", aim_names );

	s_defaults_action.generic.type = MTYPE_ACTION;
	s_defaults_action.generic.y = 70;
	s_defaults_action.generic.name = "reset defaults";
	s_defaults_action.generic.callback = Options_Defaults;
	Menu_AddItem( &s_options_menu, &s_defaults_action );

	Options_Show();
	M_PushMenu ( Options_MenuDraw, Options_MenuKey );
}

/*
=============================================================================

CREDITS

=============================================================================
*/
static int credits_start_time;
#define credits idcredits
static const char *idcredits[] =
{
	"+QUAKE II BY ID SOFTWARE",
	"",
	"+PROGRAMMING",
	"John Carmack",
	"John Cash",
	"Brian Hook",
	"",
	"+ART",
	"Adrian Carmack",
	"Kevin Cloud",
	"Paul Steed",
	"",
	"+LEVEL DESIGN",
	"Tim Willits",
	"American McGee",
	"Christian Antkow",
	"Paul Jaquays",
	"Brandon James",
	"",
	"+BIZ",
	"Todd Hollenshead",
	"Barrett (Bear) Alexander",
	"Donna Jackson",
	"",
	"",
	"+SPECIAL THANKS",
	"Ben Donges for beta testing",
	"",
	"",
	"",
	"",
	"",
	"",
	"+ADDITIONAL SUPPORT",
	"",
	"+LINUX PORT AND CTF",
	"Dave \"Zoid\" Kirsch",
	"",
	"+CINEMATIC SEQUENCES",
	"Ending Cinematic by Blur Studio - ",
	"Venice, CA",
	"",
	"Environment models for Introduction",
	"Cinematic by Karl Dolgener",
	"",
	"Assistance with environment design",
	"by Cliff Iwai",
	"",
	"+SOUND EFFECTS AND MUSIC",
	"Sound Design by Soundelux Media Labs.",
	"Music Composed and Produced by",
	"Soundelux Media Labs.  Special thanks",
	"to Bill Brown, Tom Ozanich, Brian",
	"Celano, Jeff Eisner, and The Soundelux",
	"Players.",
	"",
	"\"Level Music\" by Sonic Mayhem",
	"www.sonicmayhem.com",
	"",
	"\"Quake II Theme Song\"",
	"(C) 1997 Rob Zombie. All Rights",
	"Reserved.",
	"",
	"Track 10 (\"Climb\") by Jer Sypult",
	"",
	"Voice of computers by",
	"Carly Staehlin-Taylor",
	"",
	"+THANKS TO ACTIVISION",
	"+IN PARTICULAR:",
	"",
	"John Tam",
	"Steve Rosenthal",
	"Marty Stratton",
	"Henk Hartong",
	"",
	"Quake II(tm) (C)1997 Id Software, Inc.",
	"All Rights Reserved.  Distributed by",
	"Activision, Inc. under license.",
	"Quake II(tm), the Id Software name,",
	"the \"Q II\"(tm) logo and id(tm)",
	"logo are trademarks of Id Software,",
	"Inc. Activision(R) is a registered",
	"trademark of Activision, Inc. All",
	"other trademarks and trade names are",
	"properties of their respective owners.",
	0
};

void M_Credits_MenuDraw( void )
{
	int i, y;

	/*
	** draw the credits
	*/
	for ( i = 0, y = viddef.height - ( ( cls.realtime - credits_start_time ) / 40.0F ); credits[i] && y < viddef.height; y += 10, i++ )
	{
		int j, stringoffset = 0;
		int bold = false;

		if ( y <= -8 )
			continue;

		if ( credits[i][0] == '+' )
		{
			bold = true;
			stringoffset = 1;
		}
		else
		{
			bold = false;
			stringoffset = 0;
		}

		for ( j = 0; credits[i][j+stringoffset]; j++ )
		{
			int x;

			x = ( viddef.width - strlen( credits[i] ) * 8 - stringoffset * 8 ) / 2 + ( j + stringoffset ) * 8;

			if ( bold )
				re.DrawChar( x, y, credits[i][j+stringoffset] + 128 );
			else
				re.DrawChar( x, y, credits[i][j+stringoffset] );
		}
	}

	if ( y < 0 )
		credits_start_time = cls.realtime;
}

static const char *M_Credits_Key( int key )
{
	if (key == K_ESCAPE || key == K_ENTER)
		M_PopMenu ();
	return NULL;
}

void M_Menu_Credits_f( void )
{
	credits_start_time = cls.realtime;
	M_PushMenu( M_Credits_MenuDraw, M_Credits_Key);
}

/*
=============================================================================

GAME MENU

=============================================================================
*/

static menuframework_s	s_game_menu;
static menuaction_s		s_game_actions[6];

static void StartGame( void )
{
	quake_loading();
	// disable updates and start the cinematic going
	cl.servercount = -1;
	M_ForceMenuOff ();
	Cvar_SetValue( "deathmatch", 0 );
	Cvar_SetValue( "coop", 0 );

	Cvar_SetValue( "gamerules", 0 );		//PGM

	Cbuf_AddText ("loading ; killserver ; wait ; newgame\n");
	cls.key_dest = key_game;
}

static void NewGameFunc( void *self )
{
	Cvar_ForceSet( "skill", va("%i", ((menuaction_s *)self)->generic.localdata[0] ) );
	StartGame();
}

static void LoadGameFunc( void *unused )
{
	M_Menu_LoadGame_f ();
}

static void SaveGameFunc( void *unused )
{
	M_Menu_SaveGame_f();
}

static void CreditsFunc( void *unused )
{
	M_Menu_Credits_f();
}

static void Game_MenuDraw( void )
{
	M_Banner( "m_banner_game" );
	Menu_AdjustCursor( &s_game_menu, 1 );
	Menu_Draw( &s_game_menu );
}

static const char *Game_MenuKey( int key )
{
	return Default_MenuKey( &s_game_menu, key );
}

void M_Menu_Game_f (void)
{
	static const struct { char *name; int y; void (*func)( void * ); } k[6] =
	{
		{ "easy", 0, NewGameFunc }, { "medium", 10, NewGameFunc }, { "hard", 20, NewGameFunc },
		{ "load game", 35, LoadGameFunc }, { "save game", 45, SaveGameFunc }, { "credits", 60, CreditsFunc },
	};
	int i;

	s_game_menu.x = viddef.width / 2;
	s_game_menu.nitems = 0;
	for (i = 0; i < 6; i++)
	{
		s_game_actions[i].generic.type = MTYPE_ACTION;
		s_game_actions[i].generic.flags = QMF_LEFT_JUSTIFY;
		s_game_actions[i].generic.y = k[i].y;
		s_game_actions[i].generic.name = k[i].name;
		s_game_actions[i].generic.callback = k[i].func;
		s_game_actions[i].generic.localdata[0] = i;
		Menu_AddItem( &s_game_menu, &s_game_actions[i] );
	}
	M_PushMenu( Game_MenuDraw, Game_MenuKey );
}

/*
=============================================================================

LOAD AND SAVE GAME MENUS

=============================================================================
*/

// the game as it was left, the beginning of its level, and the player's own
#define	MAX_SAVEGAMES	8
static char *const m_savedirs[MAX_SAVEGAMES] = { "last", "save0", "save1", "save2", "save3", "save4", "save5", "save6" };

static menuframework_s	s_savegame_menu, s_loadgame_menu;
static menuaction_s		s_slot_actions[MAX_SAVEGAMES];

static char		m_savestrings[MAX_SAVEGAMES][40];
static qboolean	m_savevalid[MAX_SAVEGAMES];

static void Create_Savestrings (void)
{
	int		i;
	FILE	*f;
	char	name[MAX_OSPATH], says[32];
	static char *const before[MAX_SAVEGAMES] = { "LAST GAME  ", "LEVEL START  ", "", "", "", "", "", "" };

	for (i=0 ; i<MAX_SAVEGAMES ; i++)
	{
		Com_sprintf (name, sizeof(name), "%s/save/%s/server.ssv", FS_Gamedir(), m_savedirs[i]);
		f = fopen (name, "rb");
		m_savevalid[i] = f && fread (says, 1, sizeof(says), f) == sizeof(says);
		if (f)
			fclose (f);
		says[31] = 0;
		Com_sprintf (m_savestrings[i], sizeof(m_savestrings[i]), "%s%s", before[i], m_savevalid[i] ? says : "<EMPTY>");
	}
}

static void LoadGameCallback( void *self )
{
	const int i = ((menuaction_s *)self)->generic.localdata[0];

	if ( m_savevalid[i] )
	{
		Cbuf_AddText (va("load %s\n", m_savedirs[i]) );
		M_ForceMenuOff ();
	}
}

static void SaveGameCallback( void *self )
{
	Cbuf_AddText (va("save %s\n", m_savedirs[((menuaction_s *)self)->generic.localdata[0]] ));
	M_ForceMenuOff ();
}

static void Slots( menuframework_s *m, int from, void (*func)( void * ) )
{
	int i;

	Create_Savestrings();
	m->x = viddef.width / 2 - 120;
	m->nitems = 0;
	for ( i = from; i < MAX_SAVEGAMES; i++ )
	{
		s_slot_actions[i].generic.type = MTYPE_ACTION;
		s_slot_actions[i].generic.name = m_savestrings[i];
		s_slot_actions[i].generic.flags = QMF_LEFT_JUSTIFY;
		s_slot_actions[i].generic.localdata[0] = i;
		s_slot_actions[i].generic.callback = func;
		s_slot_actions[i].generic.y = ( i - from ) * 10;
		Menu_AddItem( m, &s_slot_actions[i] );
	}
}

static void LoadGame_MenuDraw( void )
{
	M_Banner( "m_banner_load_game" );
	Menu_AdjustCursor( &s_loadgame_menu, 1 );
	Menu_Draw( &s_loadgame_menu );
}

static const char *LoadGame_MenuKey( int key )
{
	return Default_MenuKey( &s_loadgame_menu, key );
}

void M_Menu_LoadGame_f (void)
{
	Slots( &s_loadgame_menu, 0, LoadGameCallback );
	for (s_loadgame_menu.cursor = 0 ; s_loadgame_menu.cursor < MAX_SAVEGAMES-1 && !m_savevalid[s_loadgame_menu.cursor] ; )
		s_loadgame_menu.cursor++;		// Recon: the first there is
	if (cl.frame.playerstate.stats[STAT_HEALTH] <= 0 && cls.state == ca_active && !cl.attractloop && m_savevalid[1])
		s_loadgame_menu.cursor = 1;		// ... he is dead: the level again
	M_PushMenu( LoadGame_MenuDraw, LoadGame_MenuKey );
}

static void SaveGame_MenuDraw( void )
{
	M_Banner( "m_banner_save_game" );
	Menu_AdjustCursor( &s_savegame_menu, 1 );
	Menu_Draw( &s_savegame_menu );
}

static const char *SaveGame_MenuKey( int key )
{
	return Default_MenuKey( &s_savegame_menu, key );
}

void M_Menu_SaveGame_f (void)
{
	if (!Com_ServerState() || cl.attractloop || Cvar_VariableValue ("maxclients") != 1)
		return;		// not playing a game

	Slots( &s_savegame_menu, 2, SaveGameCallback );
	M_PushMenu( SaveGame_MenuDraw, SaveGame_MenuKey );
}

/*
=======================================================================

QUIT MENU

=======================================================================
*/

static const char *M_Quit_Key (int key)
{
	switch (key)
	{
	case K_ESCAPE:
	case 'n':
		M_PopMenu ();
		break;

	case 'y':
		M_ForceMenuOff ();
		Cbuf_AddText ("leave\n");
		break;
	}
	return NULL;
}

static void M_Quit_Draw (void)
{
	int		w, h;

	re.DrawGetPicSize (&w, &h, "quit");
	re.DrawPic ( (viddef.width-w)/2, (viddef.height-h)/2, "quit");
	re.DrawFill (0, viddef.height - 11, viddef.width, 11, 0);
	Menu_DrawString (viddef.width / 2 - 23 * 4, viddef.height - 10, "usr1: yes      usr2: no");
}

void M_Menu_Quit_f (void)
{
	if (cls.key_dest != key_menu || m_drawfunc != M_Quit_Draw)
		M_PushMenu (M_Quit_Draw, M_Quit_Key);
}

/* Recon: any other question. */
static char	m_ask[96], m_askcmd[24];

static const char *M_Ask_Key (int key)
{
	if (!m_askcmd[0])
		M_PopMenu ();
	else if (key == 'y')
	{
		M_ForceMenuOff ();
		Cbuf_AddText (va("%s\n", m_askcmd));
	}
	else if (key == 'n' || key == K_ESCAPE)
		M_PopMenu ();
	return NULL;
}

static void M_Ask_Draw (void)
{
	const int	w = (strlen (m_ask) > 24 ? strlen (m_ask) : 24) * 8 + 24;
	const int	x = (viddef.width - w) / 2, y = viddef.height / 2 - 24;

	re.DrawFill (x, y - 10, w, 52, 208);
	re.DrawFill (x + 1, y - 9, w - 2, 50, 0);
	Menu_DrawString (viddef.width / 2 - strlen (m_ask) * 4, y + 4, m_ask);
	if (m_askcmd[0])
		Menu_DrawStringDark (viddef.width / 2 - 23 * 4, y + 20, "usr1: yes      usr2: no");
	else
		Menu_DrawStringDark (viddef.width / 2 - 2 * 4, y + 20, "ok");
}

void M_Ask (const char *words, const char *command)
{
	int		i;

	Com_sprintf (m_ask, sizeof(m_ask), "%s", words);
	for (i=36 ; m_ask[i] ; i++)
		m_ask[i] = 0;
	Com_sprintf (m_askcmd, sizeof(m_askcmd), "%s", command ? command : "");
	M_PushMenu (M_Ask_Draw, M_Ask_Key);
}

qboolean M_Asks (void)
{
	return cls.key_dest == key_menu && (m_drawfunc == M_Quit_Draw || m_drawfunc == M_Ask_Draw);
}

//=============================================================================
/* Menu Subsystem */

/*
=================
M_Pad

Recon: two buttons and a finger. Which place this is for them, and what they do.
=================
*/
int M_Place (void)
{
	menucommon_s *item;

	if (M_Asks ())
		return DOOM_AT_ASK;
	item = menu_drawn ? Menu_ItemAtCursor (menu_drawn) : NULL;
	return item && item->type == MTYPE_SLIDER ? DOOM_AT_SLIDER : DOOM_AT_MENU;
}

int M_Lit (void)
{
	return menu_drawn ? (int)(((uintptr_t)menu_drawn >> 2) * 64) + menu_drawn->cursor : m_main_cursor;
}

void M_Pad (const doom_pad_t *p)
{
	static qboolean on;			// a finger is on the glass,
	static int was;				// ... and this was lit as it came
	int	i, *lit = menu_drawn ? &menu_drawn->cursor : &m_main_cursor;
	menucommon_s *item;

	if (M_Asks ())
	{
		const doom_pad_t *a = p;
		if (a->yes || (a->pick && a->x >= viddef.width / 2))
			quake_key ('y');
		else if (a->no || a->back || a->home || a->pick)
			quake_key ('n');
		return;
	}
	if (p->x >= 0)
	{
		int at = -1;

		if (!on)
			was = *lit;
		if (menu_drawn)
			at = Menu_At (menu_drawn, p->y);
		else if (m_drawfunc == M_Main_Draw)
			at = p->y / MAIN_ROW >= MAIN_ITEMS ? MAIN_ITEMS - 1 : p->y / MAIN_ROW;
		if (at >= 0 && at != *lit)
		{
			*lit = at;
			S_StartLocalSound (menu_move_sound);
		}
		item = menu_drawn ? Menu_ItemAtCursor (menu_drawn) : NULL;
		if (item && item->type == MTYPE_SLIDER && p->x > viddef.width / 2 + 8)
			Menu_SlideTo (menu_drawn, p->x);
	}
	else if (on && p->back)
		*lit = was;				// (a swipe: it only went over that line)
	on = p->x >= 0;

	for (i = p->step ; i < 0 ; i++)
		quake_key (K_UPARROW);
	for ( ; i > 0 ; i--)
		quake_key (K_DOWNARROW);
	if (p->back || p->home)
	{
		quake_key (K_ESCAPE);
		return;
	}
	item = menu_drawn ? Menu_ItemAtCursor (menu_drawn) : NULL;
	if (item && (item->type == MTYPE_SLIDER || item->type == MTYPE_SPINCONTROL))
	{
		if ((p->pick || p->again) && (p->x < 0 || item->type == MTYPE_SPINCONTROL))
		{
			Menu_NextValue (menu_drawn);
			S_StartLocalSound (menu_move_sound);
		}
	}
	else if (p->pick)
		quake_key (K_ENTER);
}

/*
=================
M_Init
=================
*/
void M_Init (void)
{
	Cmd_AddCommand ("menu_main", M_Menu_Main_f);
	Cmd_AddCommand ("menu_game", M_Menu_Game_f);
	Cmd_AddCommand ("menu_loadgame", M_Menu_LoadGame_f);
	Cmd_AddCommand ("menu_savegame", M_Menu_SaveGame_f);
	Cmd_AddCommand ("menu_credits", M_Menu_Credits_f );
	Cmd_AddCommand ("menu_multiplayer", M_Menu_Multiplayer_f );
	Cmd_AddCommand ("menu_options", M_Menu_Options_f);
	Cmd_AddCommand ("menu_quit", M_Menu_Quit_f);
	Cvar_Get ("rb_light", Q2_LIGHT, CVAR_ARCHIVE);
	Cvar_Get ("rb_tilt", "5", CVAR_ARCHIVE);
	Cvar_Get ("rb_aim", "1", CVAR_ARCHIVE);
}

/*
=================
M_Draw
=================
*/
void M_Draw (void)
{
	if (cls.key_dest != key_menu)
		return;

	// repaint everything next frame
	SCR_DirtyScreen ();

	// dim everything behind it down
	if (cl.cinematictime > 0)
		re.DrawFill (0,0,viddef.width, viddef.height, 0);
	else
		re.DrawFadeScreen ();

	menu_drawn = NULL;
	menu_top = 0;
	m_drawfunc ();

	// delay playing the enter sound until after the
	// menu has been drawn, to avoid delay while
	// caching images
	if (m_entersound)
	{
		S_StartLocalSound( menu_in_sound );
		m_entersound = false;
	}
}


/*
=================
M_Keydown
=================
*/
void M_Keydown (int key)
{
	const char *s;

	if (m_keyfunc)
		if ( ( s = m_keyfunc( key ) ) != 0 )
			S_StartLocalSound( ( char * ) s );
}


