/***************************************************************************
 *                                 devreader-xdp.h
 *                              -------------------
 *     A fake network device that shows the Minecraft XDP filter's verdicts:
 *     In = blocked (dropped) bytes, Out = allowed (passed) bytes.
 *
 *     The counts are read from the XDP loader's Prometheus endpoint (see
 *     xdp-loader loader/metrics.rs). The device is on by default; set the
 *     XDPLOAD_METRICS environment variable to override:
 *         unset / "1" / "true" / "on"      -> default http://127.0.0.1:1999/metrics
 *         "0" / "false" / "off" / "no"     -> disabled
 *         otherwise                        -> treated as a metrics URL
 *     XDPLOAD_DEVICE overrides the fake interface's name (default "xdp").
 ***************************************************************************/

#ifndef DEVREADER_XDP_H
#define DEVREADER_XDP_H

#include <string>

#include "devreader.h"

class DevReaderXdp : public DevReader
{
    public:
        static bool isEnabled();
        static std::string getDeviceName();
        static std::string getMetricsUrl();
        // Name of the real interface that carries the XDP edge ("eth0",
        // "ens3", ...), read from the loader's xdp_edge_interface metric.
        // Returns "" when no edge is reachable/enabled.
        static std::string getProtectedInterface();
        // Fetches the edge's cumulative allowed (passed) and blocked (dropped)
        // bytes once. Returns false when the endpoint is unreachable.
        static bool getAllowedAndBlocked(unsigned long long& allowedBytes,
                                         unsigned long long& blockedBytes);

        DevReaderXdp(const std::string& deviceName);
        virtual ~DevReaderXdp();

    protected:
        virtual void readFromDevice(DataFrame& dataFrame);

    private:
        bool fetchMetrics(unsigned long long& droppedBytes,
                          unsigned long long& incomingBytes,
                          unsigned long long& droppedPackets,
                          unsigned long long& verified);

        std::string m_metricsUrl;
};

#endif