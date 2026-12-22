#pragma once
#include <cstdint>

// Global engine accessor (set in main.cpp)

namespace User32 {
/**
 * GuestPtr<T> - Smart pointer for 32-bit guest addresses
 * 
 * Wraps a 32-bit guest virtual address and provides pointer-like semantics.
 * Automatically translates to host pointers using the execution engine.
 * 
 * Usage:
 *   GuestPtr<char> guestStr = 0x401000;
 *   printf("%s", guestStr.get()); // Safe access
 *   char c = guestStr[5];          // Array access
 *   if (guestStr) { ... }          // Null check
 */
template<typename T>
class GuestPtr {
private:
    uint32_t m_guestAddr;

public:
    // Constructors
    GuestPtr() : m_guestAddr(0) {}
    GuestPtr(uint32_t addr) : m_guestAddr(addr) {}
    GuestPtr(decltype(nullptr)) : m_guestAddr(0) {}
    
    // Get raw host pointer
    T* get() const {
        if (!m_guestAddr) return nullptr;
        return (T*)guest::ptr(m_guestAddr);
    }
    
    // Pointer-like operators
    T* operator->() const { return get(); }
    T& operator*() const { return *get(); }
    T& operator[](size_t i) const { return get()[i]; }
    
    // Boolean conversion (null check)
    explicit operator bool() const { return m_guestAddr != 0; }
    
    // Get guest address
    uint32_t addr() const { return m_guestAddr; }
    
    // Comparison operators
    bool operator==(const GuestPtr& other) const { return m_guestAddr == other.m_guestAddr; }
    bool operator!=(const GuestPtr& other) const { return m_guestAddr != other.m_guestAddr; }
    bool operator==(decltype(nullptr)) const { return m_guestAddr == 0; }
    bool operator!=(decltype(nullptr)) const { return m_guestAddr != 0; }
    
    // Pointer arithmetic
    GuestPtr operator+(size_t offset) const {
        return GuestPtr(m_guestAddr + offset * sizeof(T));
    }
    
    GuestPtr operator-(size_t offset) const {
        return GuestPtr(m_guestAddr - offset * sizeof(T));
    }
    
    GuestPtr& operator+=(size_t offset) {
        m_guestAddr += offset * sizeof(T);
        return *this;
    }
    
    GuestPtr& operator-=(size_t offset) {
        m_guestAddr -= offset * sizeof(T);
        return *this;
    }
    
    // Pre/post increment/decrement
    GuestPtr& operator++() { m_guestAddr += sizeof(T); return *this; }
    GuestPtr operator++(int) { GuestPtr tmp = *this; ++(*this); return tmp; }
    GuestPtr& operator--() { m_guestAddr -= sizeof(T); return *this; }
    GuestPtr operator--(int) { GuestPtr tmp = *this; --(*this); return tmp; }
};

// Type aliases for common cases
using GuestString = GuestPtr<char>;
using GuestWString = GuestPtr<wchar_t>;
using GuestVoidPtr = GuestPtr<void>;
} // namespace User32
