#ifndef _WCC_DARWIN_SYS_EVENT_H
#define _WCC_DARWIN_SYS_EVENT_H

#include <sys/types.h>
#include <bits/timespec.h>

#define EVFILT_READ     (-1)
#define EVFILT_WRITE    (-2)
#define EVFILT_AIO      (-3)
#define EVFILT_VNODE    (-4)
#define EVFILT_PROC     (-5)
#define EVFILT_SIGNAL   (-6)
#define EVFILT_TIMER    (-7)
#define EVFILT_MACHPORT (-8)
#define EVFILT_FS       (-9)
#define EVFILT_USER     (-10)
#define EVFILT_EXCEPT   (-15)

#define EV_ADD            0x0001
#define EV_DELETE         0x0002
#define EV_ENABLE         0x0004
#define EV_DISABLE        0x0008
#define EV_ONESHOT        0x0010
#define EV_CLEAR          0x0020
#define EV_RECEIPT        0x0040
#define EV_DISPATCH       0x0080
#define EV_UDATA_SPECIFIC 0x0100
#define EV_ERROR          0x4000
#define EV_EOF            0x8000

#define NOTE_TRIGGER    0x01000000
#define NOTE_FFNOP      0x00000000
#define NOTE_FFAND      0x40000000
#define NOTE_FFOR       0x80000000
#define NOTE_FFCOPY     0xc0000000
#define NOTE_FFCTRLMASK 0xc0000000
#define NOTE_FFLAGSMASK 0x00ffffff

#define NOTE_LOWAT 0x00000001
#define NOTE_OOB   0x00000002

#define NOTE_DELETE  0x00000001
#define NOTE_WRITE   0x00000002
#define NOTE_EXTEND  0x00000004
#define NOTE_ATTRIB  0x00000008
#define NOTE_LINK    0x00000010
#define NOTE_RENAME  0x00000020
#define NOTE_REVOKE  0x00000040
#define NOTE_FUNLOCK 0x00000100

#define NOTE_EXIT       0x80000000
#define NOTE_FORK       0x40000000
#define NOTE_EXEC       0x20000000
#define NOTE_SIGNAL     0x08000000
#define NOTE_EXITSTATUS 0x04000000

#define NOTE_SECONDS    0x00000001
#define NOTE_USECONDS   0x00000002
#define NOTE_NSECONDS   0x00000004
#define NOTE_ABSOLUTE   0x00000008
#define NOTE_LEEWAY     0x00000010
#define NOTE_CRITICAL   0x00000020
#define NOTE_BACKGROUND 0x00000040

#define KEVENT_FLAG_NONE         0x000000
#define KEVENT_FLAG_IMMEDIATE    0x000001
#define KEVENT_FLAG_ERROR_EVENTS 0x000002

#pragma pack(push, 4)
struct kevent {
  uintptr_t ident;
  int16_t filter;
  uint16_t flags;
  uint32_t fflags;
  intptr_t data;
  void *udata;
};
#pragma pack(pop)

struct kevent64_s {
  uint64_t ident;
  int16_t filter;
  uint16_t flags;
  uint32_t fflags;
  int64_t data;
  uint64_t udata;
  uint64_t ext[2];
};

#define EV_SET(event, identifier, event_filter, event_flags, filter_flags, filter_data, user_data) \
  ((void)(*(event) = (struct kevent){ \
      (identifier), (event_filter), (event_flags), (filter_flags), (filter_data), (user_data)}))
#define EV_SET64(event, identifier, event_filter, event_flags, filter_flags, filter_data, user_data, ext0, ext1) \
  ((void)(*(event) = (struct kevent64_s){ \
      (identifier), (event_filter), (event_flags), (filter_flags), (filter_data), (user_data), {(ext0), (ext1)}}))

int kqueue(void);
int kevent(int queue, const struct kevent *changes, int change_count, struct kevent *events,
           int event_count, const struct timespec *timeout);
int kevent64(int queue, const struct kevent64_s *changes, int change_count, struct kevent64_s *events,
             int event_count, unsigned int flags, const struct timespec *timeout);

#endif
