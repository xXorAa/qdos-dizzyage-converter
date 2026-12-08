#ifndef DIZ_PLAYER_FIELDS_H
#define DIZ_PLAYER_FIELDS_H

#define STATUS_IDLE			0
#define STATUS_WALK			1
#define STATUS_JUMP			2
#define STATUS_FALL			3
#define STATUS_SCRIPTED		4

#define TILE_IDLE			10			// default 
#define TILE_WALK			11			// default 
#define TILE_UP				12			// default 
#define TILE_JUMP			13			// default 
#define TILE_STUN			14			// default 
#define TILE_DEAD			15			// default 

#define DIZ_STEPX			4			// move step x
#define DIZ_STEPY			4			// move step y; used in adjustments
#define DIZ_STEPYMAX		7			// move step y; used in jumps and falls
#define DIZ_BOXW			16			// collision box width
#define DIZ_BOXH			20			// collision box height

//////////////////////////////////////////////////////////////////////////////////////////////////

#define	P_DISABLE			0			// if disabled no update and no draw
#define	P_STATUS			1			// player status
#define	P_DELAY				2			// update skips 'delay' frames (different from the animation delay that is in tile)
#define	P_LAYER				3			// player's layer
#define	P_X					4			// position x in world
#define	P_Y					5			// position y in world
#define	P_W					6			// width of the object (usually the sprite width); read-only
#define	P_H					7			// height of the object (usually the sprite height); read-only

#define	P_TILE				8			// the current tile used to draw
#define	P_FRAME				9			// the animation frame in the tile (starts with 0)
#define	P_ANIM				10			// animation playing mode (0=stop,1=normal,2=loop)
#define	P_FLIP				11			// flip: 0=none, 1=x (not yet: 2=y, 3=xy)
#define	P_COLOR				12			// color used to draw
#define	P_SHADER			13			// color used to draw
#define	P_EMOTION			14			// emotion (tile id offset from tileidle); 0=no emmotion, just idle

#define	P_DIR				15			// direction -1,0,1
#define	P_POW				16			// power jump/fall (positive value used to measure jumps or falls)

#define	P_COSTUME			17			// tile costume (id offset)
#define	P_TILEIDLE			18			// tile for idle status
#define	P_TILEWALK			19			// tile for walk status
#define	P_TILEUP			20			// tile for jump up status
#define	P_TILEJUMP			21			// tile for jump side status

#define	P_AIRLEVEL			22			// normal air 0 (full); critical AIR_LEVEL=100 (empty)
#define P_STUNLEVEL			23			// normal stun 0 (none); critical STUN_LEVEL=20 (stunned)
#define P_MATINSIDE			24			// materials inside player's box on bits
#define P_MATUNDER			25			// materials right under player's box on bits
#define P_MATCENTER			26			// material in center of player's box (at mouth point)

#define P_LIFE				27			// life energy [0,100]
#define P_CREDITS			28			// life credits [0,2]
#define P_COINS				29			// collected coins

#define P_XSAFE				30			// last safe position x in world (stable)
#define P_YSAFE				31			// last safe position x in world (stable)
#define P_SAFE				32			// if player is safe to update safe position (stable)

#define P_CUSTOMMOVE		33			// custom movement for player
#define P_DEATH				34			// cause of death

#define	P_USER				64			// user defined
#define	P_MAX				128


#define COLLIDER_HANDLE					(1<<0)
#define COLLIDER_HARD					(1<<1)

#endif
