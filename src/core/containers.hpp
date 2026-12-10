#pragma once

#include <array>
#include <span>
#include <type_traits>
#include <utility>

#include "core/types.hpp"

namespace gz {

// Fixed-capacity vector (zero heap allocation, trivially usable in .bss / stack).
template <typename T, usize Capacity>
  requires std::is_trivially_destructible_v<T>
class FixedVec {
 public:
  constexpr usize size() const noexcept { return count_; }
  constexpr bool empty() const noexcept { return count_ == 0; }
  constexpr bool full() const noexcept { return count_ >= Capacity; }
  constexpr usize capacity() const noexcept { return Capacity; }

  constexpr void clear() noexcept { count_ = 0; }
  constexpr void pop_back() noexcept {
    if (count_ > 0)
      --count_;
  }

  constexpr bool push_back(const T& v) noexcept {
    if (count_ >= Capacity)
      return false;
    data_[count_++] = v;
    return true;
  }

  constexpr bool push_back(T&& v) noexcept {
    if (count_ >= Capacity)
      return false;
    data_[count_++] = std::move(v);
    return true;
  }

  template <typename... Args>
  constexpr T* emplace_back(Args&&... args) noexcept {
    if (count_ >= Capacity)
      return nullptr;
    data_[count_] = T(std::forward<Args>(args)...);
    return &data_[count_++];
  }

  // Removes element `i`, shifting later elements down; out-of-range `i` is a no-op.
  constexpr void remove_at(usize i) noexcept {
    if (i >= count_)
      return;
    for (usize j = i + 1; j < count_; ++j)
      data_[j - 1] = std::move(data_[j]);
    --count_;
  }

  // Copies the elements of o, leaving the rest of the capacity as it was.
  constexpr void assign_active(const FixedVec& o) noexcept {
    for (usize i = 0; i < o.count_; ++i)
      data_[i] = o.data_[i];
    count_ = o.count_;
  }

  // Drops the elements from index n on.
  constexpr void truncate(usize n) noexcept {
    if (n < count_)
      count_ = n;
  }

  // Removes every element matching `pred` (order preserved); returns how many were removed.
  template <typename Pred>
  constexpr usize erase_if(Pred pred) noexcept {
    usize kept = 0;
    for (usize i = 0; i < count_; ++i) {
      if (pred(std::as_const(data_[i])))
        continue;
      if (kept != i)
        data_[kept] = std::move(data_[i]);
      ++kept;
    }
    const usize removed = count_ - kept;
    count_ = kept;
    return removed;
  }

  // Appends `v`, first dropping the oldest (front) element when full. Returns the new element.
  constexpr T& insert_evict_front(const T& v) noexcept {
    if (full())
      remove_at(0);
    data_[count_] = v;
    return data_[count_++];
  }

  // First element matching `pred`, or nullptr.
  template <typename Pred>
  constexpr T* find(Pred pred) noexcept {
    for (usize i = 0; i < count_; ++i)
      if (pred(std::as_const(data_[i])))
        return &data_[i];
    return nullptr;
  }
  template <typename Pred>
  constexpr const T* find(Pred pred) const noexcept {
    for (usize i = 0; i < count_; ++i)
      if (pred(data_[i]))
        return &data_[i];
    return nullptr;
  }

  constexpr T& front() noexcept { return data_[0]; }
  constexpr const T& front() const noexcept { return data_[0]; }
  constexpr T& back() noexcept { return data_[count_ - 1]; }
  constexpr const T& back() const noexcept { return data_[count_ - 1]; }

  constexpr T& operator[](usize i) noexcept { return data_[i]; }
  constexpr const T& operator[](usize i) const noexcept { return data_[i]; }

  constexpr T* begin() noexcept { return data_.data(); }
  constexpr T* end() noexcept { return data_.data() + count_; }
  constexpr const T* begin() const noexcept { return data_.data(); }
  constexpr const T* end() const noexcept { return data_.data() + count_; }

  constexpr std::span<T> span() noexcept { return {data_.data(), count_}; }
  constexpr std::span<const T> span() const noexcept { return {data_.data(), count_}; }

 private:
  std::array<T, Capacity> data_{};
  usize count_ = 0;
};

// Fixed-capacity ring buffer (overwrites oldest on push when full).
template <typename T, usize Capacity>
class RingBuf {
  static_assert(Capacity >= 1);

 public:
  constexpr usize size() const noexcept { return count_; }
  constexpr bool empty() const noexcept { return count_ == 0; }
  constexpr usize capacity() const noexcept { return Capacity; }

  constexpr void clear() noexcept {
    head_ = 0;
    count_ = 0;
  }

  constexpr void push(const T& v) noexcept {
    const usize idx = (head_ + count_) % Capacity;
    data_[idx] = v;
    if (count_ < Capacity)
      ++count_;
    else
      head_ = (head_ + 1) % Capacity;
  }

  constexpr const T& operator[](usize i) const noexcept { return data_[(head_ + i) % Capacity]; }
  constexpr T& operator[](usize i) noexcept { return data_[(head_ + i) % Capacity]; }

  // Iterates oldest to newest.
  template <typename Buf, typename Ref>
  class Iter {
   public:
    constexpr Iter(Buf* buf, usize i) noexcept : buf_(buf), i_(i) {}
    constexpr Ref operator*() const noexcept { return (*buf_)[i_]; }
    constexpr Iter& operator++() noexcept {
      ++i_;
      return *this;
    }
    constexpr bool operator==(const Iter& o) const noexcept { return i_ == o.i_; }

   private:
    Buf* buf_;
    usize i_;
  };
  using iterator = Iter<RingBuf, T&>;
  using const_iterator = Iter<const RingBuf, const T&>;

  constexpr iterator begin() noexcept { return {this, 0}; }
  constexpr iterator end() noexcept { return {this, count_}; }
  constexpr const_iterator begin() const noexcept { return {this, 0}; }
  constexpr const_iterator end() const noexcept { return {this, count_}; }

 private:
  std::array<T, Capacity> data_{};
  usize head_ = 0;
  usize count_ = 0;
};

// Type-safe bitmask wrapper for scoped enums (C++23 std::to_underlying).
template <typename Enum>
  requires std::is_enum_v<Enum>
class BitFlags {
 public:
  using Raw = std::underlying_type_t<Enum>;

  constexpr BitFlags() noexcept = default;
  constexpr explicit BitFlags(Raw raw) noexcept : bits_(raw) {}
  constexpr BitFlags(Enum bit) noexcept : bits_(std::to_underlying(bit)) {}

  constexpr Raw raw() const noexcept { return bits_; }
  constexpr bool any() const noexcept { return bits_ != 0; }
  constexpr explicit operator bool() const noexcept { return any(); }
  constexpr bool has(Enum bit) const noexcept {
    const auto m = std::to_underlying(bit);
    return (bits_ & m) == m;
  }
  constexpr bool has(BitFlags mask) const noexcept { return (bits_ & mask.bits_) == mask.bits_; }
  constexpr void set(Enum bit) noexcept { bits_ |= std::to_underlying(bit); }
  constexpr void clear(Enum bit) noexcept { bits_ &= ~std::to_underlying(bit); }
  constexpr void toggle(Enum bit) noexcept { bits_ ^= std::to_underlying(bit); }

  constexpr BitFlags operator|(BitFlags o) const noexcept { return BitFlags(bits_ | o.bits_); }
  constexpr BitFlags operator&(BitFlags o) const noexcept { return BitFlags(bits_ & o.bits_); }
  constexpr BitFlags operator^(BitFlags o) const noexcept { return BitFlags(bits_ ^ o.bits_); }
  constexpr BitFlags operator~() const noexcept { return BitFlags(static_cast<Raw>(~bits_)); }
  constexpr BitFlags& operator|=(BitFlags o) noexcept {
    bits_ |= o.bits_;
    return *this;
  }
  constexpr BitFlags& operator&=(BitFlags o) noexcept {
    bits_ &= o.bits_;
    return *this;
  }
  constexpr BitFlags& operator^=(BitFlags o) noexcept {
    bits_ ^= o.bits_;
    return *this;
  }
  constexpr bool operator==(const BitFlags&) const noexcept = default;

 private:
  Raw bits_ = 0;
};

}  // namespace gz
