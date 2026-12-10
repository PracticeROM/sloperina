#pragma once

#include "core/types.hpp"

// Real C++ declarations for Nintendo SDK functions exported by sdk / main.
// Using matching namespaces and parameter types lets aarch64-none-elf-g++ generate exact
// Itanium C++ ABI mangled symbols with zero hand-mangled _ZN... strings.

extern "C" void nnMain();

namespace nn::hid {

struct NpadFullKeyState {
  gz::i64 sampling_number;
  gz::u64 buttons;
  gz::i32 lx, ly, rx, ry;
  gz::u32 attributes;
};
struct NpadHandheldState : NpadFullKeyState {};
struct NpadJoyDualState : NpadFullKeyState {};
struct NpadJoyLeftState : NpadFullKeyState {};
struct NpadJoyRightState : NpadFullKeyState {};

int GetNpadStates(NpadFullKeyState* out, int count, const gz::u32& id);
int GetNpadStates(NpadHandheldState* out, int count, const gz::u32& id);
int GetNpadStates(NpadJoyDualState* out, int count, const gz::u32& id);
int GetNpadStates(NpadJoyLeftState* out, int count, const gz::u32& id);
int GetNpadStates(NpadJoyRightState* out, int count, const gz::u32& id);

namespace detail {
void GetNpadStates(int* out_count, NpadFullKeyState* out, int count, const gz::u32& id);
void GetNpadStates(int* out_count, NpadHandheldState* out, int count, const gz::u32& id);
void GetNpadStates(int* out_count, NpadJoyDualState* out, int count, const gz::u32& id);
}  // namespace detail

}  // namespace nn::hid

namespace nn::fs {

struct FileHandle {
  void* handle;
};

struct DirectoryHandle {
  void* handle;
};

struct WriteOption {
  int flags;
};

gz::u32 MountSdCard(const char* name);
gz::u32 MountSdCardForDebug(const char* name);
gz::u32 CreateDirectory(const char* path);
gz::u32 CreateFile(const char* path, long size);
gz::u32 DeleteFile(const char* path);
gz::u32 OpenFile(FileHandle* out, const char* path, int mode);
void CloseFile(FileHandle handle);
gz::u32 GetFileSize(long* out_size, FileHandle handle);
gz::u32 ReadFile(unsigned long* out_read, FileHandle handle, long offset, void* buf, unsigned long size);
gz::u32 WriteFile(FileHandle handle, long offset, const void* buf, unsigned long size, const WriteOption& opt);

}  // namespace nn::fs

namespace nn::time {

struct PosixTime {
  gz::i64 value;
};

struct CalendarTime {
  gz::i16 year;
  gz::i8 month;
  gz::i8 day;
  gz::i8 hour;
  gz::i8 minute;
  gz::i8 second;
};

struct CalendarAdditionalInfo {
  gz::u8 raw[64];
};

bool IsInitialized();

namespace StandardUserSystemClock {
gz::u32 GetCurrentTime(PosixTime* out);
}  // namespace StandardUserSystemClock

gz::u32 ToCalendarTime(CalendarTime* out, CalendarAdditionalInfo* info, const PosixTime& time);

}  // namespace nn::time
