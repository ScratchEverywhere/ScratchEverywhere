#pragma once

#include "value.hpp"
#include <cstddef>
#include <cstring>
#include <new>
#include <utility>

class ValueList {
  public:
    using value_type = Value;
    using const_iterator = const Value *;

    ValueList() = default;
    ValueList(const ValueList &other) {
        reserve(other.size());
        for (const Value &value : other)
            ::new (static_cast<void *>(end_++)) Value(value);
    }
    ValueList(ValueList &&other) noexcept { swap(other); }
    ValueList &operator=(ValueList other) noexcept {
        swap(other);
        return *this;
    }
    ~ValueList() {
        clear();
        ::operator delete(base_);
    }

    size_t size() const { return static_cast<size_t>(end_ - begin_); }
    bool empty() const { return begin_ == end_; }
    size_t capacity() const { return static_cast<size_t>(capacityEnd_ - base_); }

    const Value &get(size_t index) const { return begin_[index]; }
    const Value &back() const { return end_[-1]; }
    const_iterator begin() const { return begin_; }
    const_iterator end() const { return end_; }

    void set(size_t index, Value value) { begin_[index] = std::move(value); }

    void push_back(const Value &value) {
        if (end_ == capacityEnd_) {
            growAndPush(Value(value));
            return;
        }
        ::new (static_cast<void *>(end_)) Value(value);
        end_++;
    }
    void push_back(Value &&value) {
        if (end_ == capacityEnd_) {
            growAndPush(Value(std::move(value)));
            return;
        }
        ::new (static_cast<void *>(end_)) Value(std::move(value));
        end_++;
    }

    void pop_back() {
        (--end_)->~Value();
        if (begin_ == end_) begin_ = end_ = base_;
    }

    void insert(size_t position, Value value) {
        if (position < size() / 2 && begin_ != base_) {
            relocate(begin_ - 1, begin_, position);
            begin_--;
        } else {
            if (end_ == capacityEnd_) makeRoom();
            relocate(begin_ + position + 1, begin_ + position, size() - position);
            end_++;
        }
        ::new (static_cast<void *>(begin_ + position)) Value(std::move(value));
    }

    void erase(size_t position) {
        begin_[position].~Value();
        if (position < size() / 2) {
            relocate(begin_ + 1, begin_, position);
            begin_++;
        } else {
            relocate(begin_ + position, begin_ + position + 1, size() - position - 1);
            end_--;
        }
        if (begin_ == end_) begin_ = end_ = base_;
    }

    void insertThenErase(size_t inserted, Value value, size_t erased) {
        if (erased == inserted) return;
        const size_t target = erased > inserted ? inserted : inserted - 1;
        const size_t source = erased > inserted ? erased - 1 : erased;
        begin_[source].~Value();
        if (source > target) relocate(begin_ + target + 1, begin_ + target, source - target);
        else relocate(begin_ + source, begin_ + source + 1, target - source);
        ::new (static_cast<void *>(begin_ + target)) Value(std::move(value));
    }

    void clear() {
        for (Value *value = begin_; value != end_; value++)
            value->~Value();
        begin_ = end_ = base_;
    }

    void reserve(size_t count) {
        if (count > static_cast<size_t>(capacityEnd_ - begin_)) reallocate(count);
    }

    void swap(ValueList &other) noexcept {
        std::swap(begin_, other.begin_);
        std::swap(end_, other.end_);
        std::swap(capacityEnd_, other.capacityEnd_);
        std::swap(base_, other.base_);
    }

  private:
    Value *begin_ = nullptr;
    Value *end_ = nullptr;
    Value *capacityEnd_ = nullptr;
    Value *base_ = nullptr;

    static void relocate(Value *to, const Value *from, size_t count) {
        if (count != 0) std::memmove(static_cast<void *>(to), static_cast<const void *>(from), count * sizeof(Value));
    }

    void growAndPush(Value value) {
        makeRoom();
        ::new (static_cast<void *>(end_)) Value(std::move(value));
        end_++;
    }

    void makeRoom() {
        const size_t count = size();
        const size_t unused = static_cast<size_t>(begin_ - base_);
        if (unused != 0 && unused >= count / 2) {
            relocate(base_, begin_, count);
            begin_ = base_;
            end_ = base_ + count;
        } else reallocate(count != 0 ? count * 2 : 4);
    }

    void reallocate(size_t newCapacity) {
        const size_t count = size();
        Value *storage = static_cast<Value *>(::operator new(newCapacity * sizeof(Value)));
        relocate(storage, begin_, count);
        ::operator delete(base_);
        base_ = begin_ = storage;
        end_ = storage + count;
        capacityEnd_ = storage + newCapacity;
    }
};
