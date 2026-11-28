#ifndef NOTIFICATION_H
#define NOTIFICATION_H

#include <cstdint>
#include <cstddef>

constexpr int NOTIFICATION_MAX_COUNT = 8;
constexpr size_t NOTIFICATION_TITLE_LENGTH = 48;
constexpr size_t NOTIFICATION_TEXT_LENGTH = 160;

struct Notification
{
    char title[NOTIFICATION_TITLE_LENGTH];
    char text[NOTIFICATION_TEXT_LENGTH];
};

extern int notification_count;

void notification_push(const char* title, const char* text);
void notification_clear();
const Notification* notification_get(int index);

#endif // NOTIFICATION_H
