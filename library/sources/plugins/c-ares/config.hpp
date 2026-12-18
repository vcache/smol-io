#pragma once

namespace YAML { class Node; }

#include <chrono>
#include <optional>
#include <string>
#include <unordered_set>
#include <vector>

namespace smolio::plugins::cares
{
    struct Config
    {
        using StringList = std::vector<std::string>;
        using StringSet = std::unordered_set<std::string>;
        using Nanos = std::chrono::nanoseconds;

        struct FailoverOptions
        {
            size_t _retryChance;
            size_t _retryDelay;
        };

        std::optional<StringSet>       _flags;
        std::optional<Nanos>           _timeout;
        std::optional<int>             _tries;
        std::optional<int>             _ndots;
        std::optional<int>             _udpPort;
        std::optional<int>             _tcpPort;
        std::optional<StringList>      _servers;
        std::optional<StringList>      _domains;
        std::optional<std::string>     _lookups;
        std::optional<StringList>      _sortlist;
        std::optional<int>             _socketSendBufferSize;
        std::optional<int>             _socketReceiveBufferSize;
        std::optional<int>             _ednspsz;
        std::optional<std::string>     _resolveConfPath;
        std::optional<std::string>     _hostsPath;
        std::optional<int>             _udpMaxQueries;
        std::optional<Nanos>           _maxTimeout;
        std::optional<Nanos>           _qcacheMaxTtl;
        std::optional<FailoverOptions> _failoverOptions;
    };

    Config parse(YAML::Node const &);
}