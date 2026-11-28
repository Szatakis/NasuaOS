#include "notification_manager.hpp"

#include "libs/libc/libc.hpp"

int notification_count = 0;

static Notification notifications[NOTIFICATION_MAX_COUNT];

static void notification_copy(char* destination, size_t capacity, const char* source)
{
    size_t index = 0;
    if (source != nullptr)
    {
        while (source[index] != '\0' && index + 1 < capacity)
        {
            destination[index] = source[index];
            ++index;
        }
    }
    destination[index] = '\0';
}

void notification_push(const char* title, const char* text)
{
    if (notification_count >= NOTIFICATION_MAX_COUNT)
    {
        for (int index = 1; index < NOTIFICATION_MAX_COUNT; ++index)
        {
            notifications[index - 1] = notifications[index];
        }
        --notification_count;
    }

    for (int index = notification_count; index > 0; --index)
    {
        notifications[index] = notifications[index - 1];
    }

    notification_copy(notifications[0].title, sizeof(notifications[0].title), title);
    notification_copy(notifications[0].text, sizeof(notifications[0].text), text);
    ++notification_count;
}

void notification_clear()
{
    notification_count = 0;
}

const Notification* notification_get(int index)
{
    if (index < 0 || index >= notification_count)
    {
        return nullptr;
    }
    return &notifications[index];
}
