/*
 * Fooyin
 * Copyright © 2026, Luke Taylor <luket@pm.me>
 *
 * Fooyin is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * Fooyin is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with Fooyin.  If not, see <http://www.gnu.org/licenses/>.
 *
 */

#pragma once

// std::move_only_function is C++23; libc++ on some platforms (e.g. FreeBSD)
// does not implement it yet.  Provide a minimal virtual-dispatch polyfill.

#include <functional>

#ifdef __cpp_lib_move_only_function

namespace Fooyin {
template <typename Sig>
using MoveOnlyFunction = std::move_only_function<Sig>;
} // namespace Fooyin

#else

#include <cassert>
#include <memory>
#include <type_traits>
#include <utility>

namespace Fooyin {
template <typename Signature>
class MoveOnlyFunction;

template <typename R, typename... Args>
class MoveOnlyFunction<R(Args...)>
{
private:
    struct CallableBase
    {
        virtual ~CallableBase()        = default;
        virtual R invoke(Args... args) = 0;
    };

    template <typename F>
    struct CallableImpl final : CallableBase
    {
        mutable F func;

        template <typename G>
        explicit CallableImpl(G&& g)
            : func(std::forward<G>(g))
        { }

        R invoke(Args... args) override
        {
            if constexpr(std::is_void_v<R>) {
                std::invoke(func, std::forward<Args>(args)...);
            }
            else {
                return std::invoke(func, std::forward<Args>(args)...);
            }
        }
    };

    std::unique_ptr<CallableBase> m_callable;

public:
    MoveOnlyFunction() noexcept = default;

    MoveOnlyFunction(std::nullptr_t) noexcept
        : MoveOnlyFunction()
    { }

    MoveOnlyFunction(MoveOnlyFunction&&) noexcept            = default;
    MoveOnlyFunction& operator=(MoveOnlyFunction&&) noexcept = default;

    MoveOnlyFunction(const MoveOnlyFunction&)            = delete;
    MoveOnlyFunction& operator=(const MoveOnlyFunction&) = delete;

    template <typename F>
        requires(!std::is_same_v<std::decay_t<F>, MoveOnlyFunction>
                 && std::is_invocable_r_v<R, std::decay_t<F>&, Args...>)
    MoveOnlyFunction(F&& f)
        : m_callable(std::make_unique<CallableImpl<std::decay_t<F>>>(std::forward<F>(f)))
    { }

    MoveOnlyFunction& operator=(std::nullptr_t) noexcept
    {
        m_callable.reset();
        return *this;
    }

    template <typename F>
        requires(!std::is_same_v<std::decay_t<F>, MoveOnlyFunction>
                 && std::is_invocable_r_v<R, std::decay_t<F>&, Args...>)
    MoveOnlyFunction& operator=(F&& f)
    {
        MoveOnlyFunction tmp(std::forward<F>(f));
        m_callable = std::move(tmp.m_callable);
        return *this;
    }

    [[nodiscard]] explicit operator bool() const noexcept
    {
        return static_cast<bool>(m_callable);
    }

    void swap(MoveOnlyFunction& other) noexcept
    {
        m_callable.swap(other.m_callable);
    }

    R operator()(Args... args)
    {
        if(!m_callable) {
            assert(false && "MoveOnlyFunction: called while empty");
            throw std::bad_function_call{};
        }

        return m_callable->invoke(std::forward<Args>(args)...);
    }
};

template <typename Signature>
void swap(MoveOnlyFunction<Signature>& lhs, MoveOnlyFunction<Signature>& rhs) noexcept
{
    lhs.swap(rhs);
}
} // namespace Fooyin

#endif // __cpp_lib_move_only_function

// Some versions of libc++ lack the atomic shared_ptr and weak_ptr specialisations

#include <atomic>
#include <memory>

#ifdef __cpp_lib_atomic_shared_ptr

namespace Fooyin {
template <typename T>
using AtomicSharedPtr = std::atomic<std::shared_ptr<T>>;
template <typename T>
using AtomicWeakPtr = std::atomic<std::weak_ptr<T>>;
} // namespace Fooyin

#else

#include <mutex>
#include <utility>

namespace Fooyin {

template <typename T>
class AtomicSharedPtr
{
public:
    AtomicSharedPtr() = default;
    explicit AtomicSharedPtr(std::shared_ptr<T> ptr)
        : m_ptr{std::move(ptr)}
    { }

    AtomicSharedPtr(const AtomicSharedPtr&)            = delete;
    AtomicSharedPtr& operator=(const AtomicSharedPtr&) = delete;
    AtomicSharedPtr(AtomicSharedPtr&&)                 = delete;
    AtomicSharedPtr& operator=(AtomicSharedPtr&&)      = delete;

    [[nodiscard]] std::shared_ptr<T> load(std::memory_order order = std::memory_order_seq_cst) const
    {
        return std::atomic_load_explicit(&m_ptr, order);
    }

    void store(std::shared_ptr<T> desired, std::memory_order order = std::memory_order_seq_cst)
    {
        std::atomic_store_explicit(&m_ptr, std::move(desired), order);
    }

private:
    std::shared_ptr<T> m_ptr;
};

template <typename T>
class AtomicWeakPtr
{
public:
    AtomicWeakPtr() = default;
    explicit AtomicWeakPtr(std::weak_ptr<T> ptr)
        : m_ptr{std::move(ptr)}
    { }

    [[nodiscard]] std::weak_ptr<T> load(std::memory_order = std::memory_order_seq_cst) const
    {
        const std::lock_guard lock{m_mutex};
        return m_ptr;
    }

    void store(std::weak_ptr<T> desired, std::memory_order = std::memory_order_seq_cst)
    {
        const std::lock_guard lock{m_mutex};
        m_ptr.swap(desired);
    }

private:
    mutable std::mutex m_mutex;
    std::weak_ptr<T> m_ptr;
};
} // namespace Fooyin

#endif // __cpp_lib_atomic_shared_ptr
