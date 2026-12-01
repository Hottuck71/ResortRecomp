/* The online window: what online play is doing, and the room while players gather. See net_status.c. */
#ifndef NET_STATUS_H
#define NET_STATUS_H

void net_status_open(int show);        /* show 0: tests, nothing on screen; the calls below do nothing */
void net_status(const char* format, ...); /* replaces the text */
int net_status_cancelled(void);        /* the player pressed Cancel or closed it */
void net_status_fail(const char* message); /* shows why it couldn't start, and waits until the player closes it */
void net_status_close(void);           /* everyone's in: the game's window takes over */
int net_status_self_test(const char* folder); /* draws it off-screen into BMPs; 0 if it worked */

/* The room, once this PC is in one: a seat per player, in player order. */
typedef struct {
    char name[32];
    int ping_ms; /* round trip to the host; -1 for the host itself, -2 not measured yet */
    int remote;  /* 1 with a Wii Remote, 0 the keyboard or a gamepad */
} NetRoomSeat;
/* title: "Room ABC123" or the like; me: this PC's seat; host: this PC is the host, which gets the Start button
   (pressable while start_ok). */
void net_status_room(const char* title, const NetRoomSeat* seats, unsigned count, unsigned max, unsigned me, int host,
                     int start_ok);
int net_status_start_pressed(void); /* the host pressed Start */
int net_status_shown(void);         /* the window is on screen (not a test without one) */

#endif
