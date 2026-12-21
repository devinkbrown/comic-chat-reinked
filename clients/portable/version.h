// SPDX-License-Identifier: MIT
#pragma once
// The product name and version every interface reports: in About boxes, the
// IRC real name, /sysinfo and the original client's CTCP VERSION reply
// (clients/windows/chatver.h keeps the same number).
#define COMIC_CHAT_PRODUCT "Comic Chat: Reinked"
#define COMIC_CHAT_VERSION "3.0.2"
#define COMIC_CHAT_PRODUCT_VERSION COMIC_CHAT_PRODUCT " " COMIC_CHAT_VERSION
// This release, as the CTCP VERSION reply names it.
#define COMIC_CHAT_RELEASE_NAME "Christmas Release"
#define COMIC_CHAT_GREETING "Merry Christmas!"
#if defined(_WIN32)
#define COMIC_CHAT_SYSTEM "Windows"
#elif defined(__APPLE__)
#define COMIC_CHAT_SYSTEM "macOS"
#elif defined(__FreeBSD__)
#define COMIC_CHAT_SYSTEM "FreeBSD"
#elif defined(__linux__)
#define COMIC_CHAT_SYSTEM "Linux"
#else
#define COMIC_CHAT_SYSTEM "Unix"
#endif
#define COMIC_CHAT_VERSION_REPLY \
    COMIC_CHAT_PRODUCT_VERSION " " COMIC_CHAT_RELEASE_NAME " (" COMIC_CHAT_SYSTEM ") - " COMIC_CHAT_GREETING
// Shown in every About box.
#define COMIC_CHAT_DEDICATION     "This release is dedicated, with thanks, to all of the former MSN staff, and especially to Koach and Stormy."
// The project, for Help > Report a Problem.
#define COMIC_CHAT_PROJECT_URL "https://github.com/devinkbrown/comic-chat-reinked"
#define COMIC_CHAT_ISSUES_URL COMIC_CHAT_PROJECT_URL "/issues"
