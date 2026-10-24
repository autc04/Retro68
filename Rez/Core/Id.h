#ifndef REZ_CORE_ID_H
#define REZ_CORE_ID_H

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <span>
#include <utility>
#include <vector>

// A typed, non-interconvertible index into an Arena. IDs are plain indices;
// they stay valid across vector reallocations, but references into the arena
// do not, so always store IDs.
template<class Tag>
struct Id
{
    using Rep = std::uint32_t;
    static constexpr Rep invalidRep = ~Rep{0};

    Rep value = invalidRep;

    constexpr Id() = default;
    constexpr explicit Id(Rep v) : value(v) {}

    constexpr bool valid() const { return value != invalidRep; }

    friend constexpr bool operator==(Id, Id) = default;
    friend constexpr auto operator<=>(Id, Id) = default;
};

// A contiguous range of IDs inside an arena. A Range is not an Id, so it
// cannot be passed where a single ID is expected.
template<class IdT>
struct Range
{
    IdT first{};
    std::uint32_t count = 0;

    constexpr bool empty() const { return count == 0; }
    constexpr IdT operator[](std::uint32_t i) const
    {
        assert(i < count);
        return IdT{static_cast<typename IdT::Rep>(first.value + i)};
    }
};

// Append-only arena. There is deliberately no operator[](size_t): callers must
// go through a typed ID so that IDs of different kinds cannot be mixed up.
template<class Tag, class T>
class Arena
{
public:
    using IdType = Id<Tag>;

    IdType add(T value)
    {
        IdType id{static_cast<typename IdType::Rep>(items_.size())};
        items_.push_back(std::move(value));
        return id;
    }

    // Append a whole list and return its run. The caller is responsible for
    // journaling the returned range as one allocation.
    Range<IdType> addRange(std::span<const T> values)
    {
        IdType first{static_cast<typename IdType::Rep>(items_.size())};
        items_.insert(items_.end(), values.begin(), values.end());
        return Range<IdType>{first,
                             static_cast<std::uint32_t>(values.size())};
    }

    Range<IdType> addRange(std::initializer_list<T> values)
    {
        return addRange(std::span<const T>(values.begin(), values.size()));
    }

    // Reserve a slot for two-phase construction (prefer building children
    // first). The caller must fill the slot with set().
    IdType reserve()
    {
        IdType id{static_cast<typename IdType::Rep>(items_.size())};
        items_.emplace_back();
        return id;
    }

    void set(IdType id, T value)
    {
        assert(id.valid() && id.value < items_.size());
        items_[id.value] = std::move(value);
    }

    // Drop every element at or after the given size. The caller must ensure
    // that no surviving ID refers to a dropped slot.
    void truncate(std::uint32_t size)
    {
        assert(size <= items_.size());
        items_.erase(items_.begin() + size, items_.end());
    }

    T& operator[](IdType id)
    {
        assert(id.valid() && id.value < items_.size());
        return items_[id.value];
    }

    const T& operator[](IdType id) const
    {
        assert(id.valid() && id.value < items_.size());
        return items_[id.value];
    }

    std::uint32_t size() const
    {
        return static_cast<std::uint32_t>(items_.size());
    }

    template<class F>
    void forEach(F&& f)
    {
        for(std::uint32_t i = 0; i < items_.size(); ++i)
            f(IdType{i}, items_[i]);
    }

    template<class F>
    void forEach(F&& f) const
    {
        for(std::uint32_t i = 0; i < items_.size(); ++i)
            f(IdType{i}, items_[i]);
    }

private:
    std::vector<T> items_;
};

// An arena whose elements are Ids, i.e. an id list. The tag names the list;
// the element type names what the list holds. A list is appended in one
// addRange call, so it is always one contiguous run, and IdList names that run.
template<class Tag> struct IdArenaTag;
template<class Tag> using IdArena = Arena<IdArenaTag<Tag>, Id<Tag>>;
template<class Tag> using IdList  = Range<Id<IdArenaTag<Tag>>>;

namespace std
{
template<class Tag>
struct hash<Id<Tag>>
{
    std::size_t operator()(Id<Tag> id) const noexcept
    {
        return std::hash<typename Id<Tag>::Rep>{}(id.value);
    }
};
} // namespace std

#endif // REZ_CORE_ID_H
