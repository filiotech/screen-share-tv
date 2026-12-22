// SPDX-License-Identifier: GPL-3.0-or-later
//
// Log levels shared by the native code. The values match UxPlay's logger.h
// so that library and app messages can be filtered the same way.

#ifndef LOG_LEVELS_H
#define LOG_LEVELS_H

constexpr int kLogError = 3;    // LOGGER_ERR
constexpr int kLogWarning = 4;  // LOGGER_WARNING
constexpr int kLogNotice = 5;   // LOGGER_NOTICE
constexpr int kLogInfo = 6;     // LOGGER_INFO
constexpr int kLogDebug = 7;    // LOGGER_DEBUG

#endif
