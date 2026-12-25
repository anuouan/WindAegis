#ifndef MEMORYPOINTER_H
#define MEMORYPOINTER_H

#pragma once

#include <QtGlobal>

#include <cstdlib>

// Minimal owning pointer for memory allocated with malloc()/calloc().
// Ownership is transferred on move; copying is disabled.
template <typename T>
struct MemoryPointer {
	typedef decltype(nullptr) nullptr_t;

public:
	MemoryPointer() noexcept
		: m_pointer(nullptr)
		, m_alloced(false)
	{}

	MemoryPointer(const MemoryPointer &other) = delete;
	MemoryPointer &operator=(const MemoryPointer &other) = delete;

	MemoryPointer &operator=(nullptr_t) noexcept {
		free();

		return (*this);
	}

	MemoryPointer(MemoryPointer &&other) noexcept
		: m_pointer(other.m_pointer)
		, m_alloced(other.m_alloced)
	{
		other.m_pointer = nullptr;
		other.m_alloced = false;
	}

	MemoryPointer &operator=(MemoryPointer &&other) noexcept {
		if (this != &other) {
			free();

			m_pointer = other.m_pointer;
			m_alloced = other.m_alloced;
			other.m_pointer = nullptr;
			other.m_alloced = false;
		}
		return (*this);
	}

	~MemoryPointer() {
		free();
	}

	inline T *data() const {
		return m_pointer;
	}

	inline T *operator->() const {
		return data();
	}

	inline T &operator*() const {
		return *data();
	}

	inline operator T*() const {
		return data();
	}

	inline operator bool() const noexcept {
		return data() != nullptr;
	}

	inline bool isNull() const {
		return m_pointer == nullptr;
	}

	// Takes ownership of a pointer allocated with malloc()/calloc().
	void reset(T *pointer = nullptr) noexcept {
		free();
		m_pointer = pointer;
		m_alloced = pointer != nullptr;
	}

	// Releases ownership without freeing the pointer.
	T *release() noexcept {
		T *pointer = m_pointer;
		m_pointer = nullptr;
		m_alloced = false;
		return pointer;
	}

private:
	void free() noexcept {
		if (m_alloced && m_pointer != nullptr) {
			::free(static_cast<void *>(m_pointer));
		}
		m_pointer = nullptr;
		m_alloced = false;
	}

private:
	T *m_pointer;
	bool m_alloced;
};

template <class T>
inline bool operator==(const T *o, const MemoryPointer<T> &p) {
	return o == p.operator->();
}

template<class T>
inline bool operator==(const MemoryPointer<T> &p, const T *o) {
	return p.operator->() == o;
}

template <class T>
inline bool operator==(T *o, const MemoryPointer<T> &p) {
	return o == p.operator->();
}

template<class T>
inline bool operator==(const MemoryPointer<T> &p, T *o) {
	return p.operator->() == o;
}

template<class T>
inline bool operator==(const MemoryPointer<T> &lhs, const MemoryPointer<T> &rhs) {
	return lhs.operator->() == rhs.operator->();
}

template <class T>
inline bool operator!=(const T *o, const MemoryPointer<T> &p) {
	return o != p.operator->();
}

template<class T>
inline bool operator!= (const MemoryPointer<T> &p, const T *o) {
	return p.operator->() != o;
}

template <class T>
inline bool operator!=(T *o, const MemoryPointer<T> &p) {
	return o != p.operator->();
}

template<class T>
inline bool operator!= (const MemoryPointer<T> &p, T *o) {
	return p.operator->() != o;
}

template<class T>
inline bool operator!= (const MemoryPointer<T> &lhs, const MemoryPointer<T> &rhs) {
	return lhs.operator->() != rhs.operator->();
}

#endif // MEMORYPOINTER_H
