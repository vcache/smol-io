#include <plugins/c-ares/config.hpp>

#include <smolio/core/yaml-helpers.hpp>

namespace YAML
{
    template<>
    struct convert<::smolio::plugins::cares::Config::FailoverOptions>
    {
        static bool decode(Node const & node,
                           ::smolio::plugins::cares::Config::FailoverOptions & rhs)
        {
            std::tie(rhs._retryChance, rhs._retryDelay) =
                ::smolio::core::fetchFields<size_t, size_t>(node,
                "retry-chance", "retry-delay");
            return true;
        }
    };

    template<>
    struct convert<::smolio::plugins::cares::Config>
    {
        static bool decode(Node const & node,
                           ::smolio::plugins::cares::Config & rhs)
        {
            using Config = ::smolio::plugins::cares::Config;

            std::tie(
                rhs._flags,
                rhs._timeout,
                rhs._tries,
                rhs._ndots,
                rhs._udpPort,
                rhs._tcpPort,
                rhs._servers,
                rhs._domains,
                rhs._lookups,
                rhs._sortlist,
                rhs._socketSendBufferSize,
                rhs._socketReceiveBufferSize,
                rhs._ednspsz,
                rhs._resolveConfPath,
                rhs._hostsPath,
                rhs._udpMaxQueries,
                rhs._maxTimeout,
                rhs._qcacheMaxTtl,
                rhs._failoverOptions
            ) =
                ::smolio::core::fetchFields
                    <
                        std::optional<Config::StringSet>,
                        std::optional<Config::Nanos>,
                        std::optional<int>,
                        std::optional<int>,
                        std::optional<int>,
                        std::optional<int>,
                        std::optional<Config::StringList>,
                        std::optional<Config::StringList>,
                        std::optional<std::string>,
                        std::optional<Config::StringList>,
                        std::optional<int>,
                        std::optional<int>,
                        std::optional<int>,
                        std::optional<std::string>,
                        std::optional<std::string>,
                        std::optional<int>,
                        std::optional<Config::Nanos>,
                        std::optional<Config::Nanos>,
                        std::optional<Config::FailoverOptions>
                    >
                    (node,
                        "flags",
                        "timeout",
                        "tries",
                        "ndots",
                        "udp-port",
                        "tcp-port",
                        "servers",
                        "domains",
                        "lookups",
                        "sortlist",
                        "socket-send-buffer-size",
                        "socket-receive-buffer-size",
                        "ednspsz",
                        "resolve-conf-path",
                        "hosts-path",
                        "udp-max-queries",
                        "max-timeout",
                        "qcache-max-ttl",
                        "failover-options");
            return true;
        }
    };
}

namespace smolio::plugins::cares
{
    Config parse(YAML::Node const & root)
    {
        return root.as<Config>();
    }
}