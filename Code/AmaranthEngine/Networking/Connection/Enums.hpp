#pragma once

namespace Amaranth::Network
{
    enum class Reliability
    {
        Reliable,
        Unreliable
    };

    enum class TerminateEndpoint
    {
        Local,
        Remote
    };

    enum class Role
    {
        Connector,
        Acceptor
    };

    enum class ConnectionState
    {
        Disconnected,
        Disconnecting,
        Connected,
        Connecting
    };

    enum class DisconnectReason
    {
        None,
        Unknown,
        StreamError,
        NetworkError,
        Timeout,
        ConnectTimeout,
        ConnectionRetry,
        HeartbeatTimeout,
        TransportError,
        TerminatedByClient,
        TerminatedByServer,
        TerminatedByUser,
        TerminatedByMultipleLogin,
        RemoteHostClosedConnection,
        ReliableTransportFailure,
        ReliableQueueFull,
        ConnectionRejected,
        ConnectionDeleted,
        ServerNoLevelLoaded,
        ServerError,
        ClientMigrated,
        SslFailure,
        VersionMismatch,
        NonceRejected,
        DtlsHandshakeError
    };

    enum class ConnectResult
    {
        Rejected,
        Accepted
    };

    enum class InternetProtocol
    {
        None,
        ICMP,
        IGMP,
        IpV4,
        TCP,
        UDP,
        IpV6,
        Routing,
        Fragment,
        RSVP,
        GRE,
        ESP,
        ICMPV6,
        DSTOPTS,
        SCTP,
        RAW
    };
} // namespace Amaranth::Network
