#pragma once
// Text message inbox, kept in its own flash partition ("inbox") so it survives power-off.
// Newest first: index 0 is the latest message. When full, the oldest message is dropped.

#include <stdbool.h>
#include <stdint.h>

#define INBOX_MAX 50
#define INBOX_TEXT 640  // bytes kept per message (a long SMS joined from its parts)

typedef struct {
    uint32_t seq;      // arrival order
    bool unread;
    char from[32];
    char text[INBOX_TEXT + 1];
} inbox_msg_t;

void inbox_init(void);
int inbox_count(void);
int inbox_unread(void);
const inbox_msg_t *inbox_get(int i);  // NULL if out of range
void inbox_mark_read(int i);
void inbox_delete(int i);

// Stores an incoming text. concat is "ref:total:seq" for one part of a long SMS (as the
// gateway's SMS_CONCAT), or empty: parts with the same sender and ref fill in one message,
// "[...]" standing for parts not received yet. Returns the message's index (0).
int inbox_add(const char *from, const char *text, const char *concat);
