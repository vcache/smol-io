#pragma once

#include <smolio/core/errors.hpp>
#include <smolio/core/misc.hpp>

#include <yaml-cpp/yaml.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <optional>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace YAML
{
    template<typename T>
    struct convert<std::optional<T>>
    {
        static bool decode(Node const & node,
                           std::optional<T> & rhs)
        {
            if (node.IsDefined() && !node.IsNull())
            {
                rhs = node.as<T>();
            }
            else
            {
                rhs = std::nullopt;
            }
            return true;
        }
    };

    template<>
    struct convert<std::chrono::nanoseconds>
    {
        static bool decode(Node const & node,
                           std::chrono::nanoseconds & rhs)
        {
            SMOLIO_INVARIANT(node.IsScalar(), "non-scalar value");
            std::string_view const scalar = node.Scalar();

            size_t const start = scalar.find_first_not_of(" ");
            SMOLIO_INVARIANT(start != std::string::npos, "empty scalar");

            size_t const pos = scalar.find_first_not_of("0123456789", start);
            SMOLIO_INVARIANT(pos != std::string::npos,
                             "no suffix provided (ns, us, ms, s, m, h)");

            // parse value
            std::string_view const valueStr = scalar.substr(start, pos - start);
            int64_t value = 0;
            auto [_, errorCode] = std::from_chars(valueStr.data(),
                                                  valueStr.data() + valueStr.size(),
                                                  value);
            SMOLIO_INVARIANT(errorCode == std::errc(),
                             "failed to parse numeric value: \"{}\"", valueStr);

            // parse units
            size_t const unitStart = scalar.find_first_not_of(" ", pos);
            SMOLIO_INVARIANT(unitStart != std::string::npos,
                             "no suffix provided (ns, us, ms, s, m, h)");
            size_t const unitEnd = scalar.find_last_not_of(" ") + 1;
            std::string_view const unitStr = scalar.substr(unitStart, unitEnd - unitStart);
            rhs = [unitStr, value]() -> std::chrono::nanoseconds
            {
                if (unitStr == "ns") return std::chrono::nanoseconds(value);
                if (unitStr == "us") return std::chrono::microseconds(value);
                if (unitStr == "ms") return std::chrono::milliseconds(value);
                if (unitStr == "s")  return std::chrono::seconds(value);
                if (unitStr == "m")  return std::chrono::minutes(value);
                if (unitStr == "h")  return std::chrono::hours(value);
                SMOLIO_THROW("bad suffix: \"{}\" (allowed: ns, us, ms, s, m, h)", unitStr);
            }();

            return true;
        }
    };

    template <typename K, typename V>
    struct convert<std::unordered_map<K, V>>
    {
        static bool decode(const Node & node,
                           std::unordered_map<K, V>& rhs)
        {
            SMOLIO_INVARIANT(node.IsMap(), "not a YAML object");
            rhs.clear();
            for (auto it = node.begin(); it != node.end(); ++it)
            {
                rhs.emplace(it->first.as<K>(), it->second.as<V>());
            }
            return true;
        }
    };

    template <typename T>
    struct convert<std::unordered_set<T>>
    {
        static bool decode(const Node & node,
                           std::unordered_set<T>& rhs)
        {
            SMOLIO_INVARIANT(node.IsSequence(), "not a YAML sequence");
            rhs.clear();
            rhs.reserve(node.size());
            for (auto it = node.begin(); it != node.end(); ++it)
            {
                rhs.emplace(it->as<T>());
            }
            return true;
        }
    };

    template <typename T>
    struct convert<std::vector<T>>
    {
        static bool decode(const Node & node,
                           std::vector<T>& rhs)
        {
            SMOLIO_INVARIANT(node.IsSequence(), "not a YAML sequence");
            rhs.clear();
            rhs.reserve(node.size());
            for (auto it = node.begin(); it != node.end(); ++it)
            {
                rhs.emplace_back(it->as<T>());
            }
            return true;
        }
    };
}

namespace smolio::core
{
    namespace impl // 'impl' namespace must be considered as private
    {
        template<typename T>
        struct IsOptional : public std::false_type {};

        template<typename T>
        struct IsOptional<std::optional<T>> : public std::true_type {};

        template<typename T>
        T fetchField(YAML::Node const & node, std::string const & name) try
        {
            YAML::Node value = node[name];
            if constexpr(IsOptional<T>::value)
            {
                if (!value.IsDefined() || value.IsNull()) return std::nullopt;
                return value.as<typename T::value_type>();
            }
            else
            {
                SMOLIO_INVARIANT(value.IsDefined() && !value.IsNull(),
                                 "mandatory field isn't defined or is null");
                return value.as<T>();
            }
        }
        catch(std::exception const & e)
        {
            YAML::Mark const & mark = node.Mark();
            SMOLIO_THROW("failed to parse field \"{}\" to {} (line: {}, col: {}): {}",
                         name, demangle<T>(), mark.line + 1, mark.column, e.what());
        }

        template<typename>
        using FieldNames = std::string;
    }

    /**
     * Parses and validates YAML object:
     *  - field is considered mandatory unless its type is std::optional<T>
     *  - missing mandatory fields causes an exception
     *  - type mismatych cases an exception
     *  - prescence of non-mentioned in "names" fields causes an exception
     *  - will throw an exception in case of "null"
     * */
    template<typename... Result>
    std::tuple<Result...> fetchFields(YAML::Node const & node,
                                      impl::FieldNames<Result> const & ... names)
    {
        // General validation
        SMOLIO_INVARIANT(node.IsMap(), "not a YAML object");
        std::array<std::string_view, sizeof...(Result)> const allowedNames = { names... };
        for (auto const & item : node)
        {
            std::string const & fieldName = item.first.Scalar();
            bool const found = std::ranges::find(allowedNames, fieldName) != allowedNames.end();
            SMOLIO_INVARIANT(found, "unexpected field: \"{}\"", fieldName);
        }

        // Read and parse fields
        return std::make_tuple(impl::fetchField<Result>(node, names)...);
    }

    inline size_t toSizeT(std::string_view str)
    {
        size_t value = 0;
        char const * begin = str.data();
        char const * end = begin + str.size();

        auto const [ptr, errorCode] = std::from_chars(begin, end, value);

        SMOLIO_INVARIANT(std::errc::result_out_of_range != errorCode,
                         "value exceeds size_t limits: \"{}\"", str);

        SMOLIO_INVARIANT(std::errc() == errorCode && ptr == end,
                         "failed to convert to size_t: \"{}\"", str);

        return value;
    }
}
