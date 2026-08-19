/***************************************************************************
 *                                devreader-xdp.cpp
 *                              -------------------
 *     Fake network device reporting the Minecraft XDP filter's verdicts.
 *     The counts come from the xdp-loader Prometheus endpoint and the total
 *     In/Out are mapped as:
 *         In  = blocked  = minecraft_dropped_bytes
 *         Out = allowed  = minecraft_incoming_bytes - minecraft_dropped_bytes
 *     (packets: In = dropped packets, Out = verified connections).
 ***************************************************************************/

#include "devreader-xdp.h"

#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <stdint.h>
#include <stdio.h>

#include <netdb.h>
#include <sys/types.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>

#include <sstream>
#include <string>

using namespace std;

namespace
{
    const char* const DEFAULT_URL = "http://127.0.0.1:1999/metrics";
    const char* const DEFAULT_DEVICE = "xdp";

    bool disabledValue(const string& s)
    {
        if(s.empty())
            return true;
        if(s == "0" || s == "false" || s == "off" || s == "no" || s == "disable")
            return true;
        return false;
    }

    bool enabledValue(const string& s)
    {
        if(s == "1" || s == "true" || s == "on" || s == "yes" || s == "enable")
            return true;
        return false;
    }

    // parses "http://host[:port][/path]", defaulting path to the given fallback
    bool parseUrl(const string& url, string& host, int& port, string& path)
    {
        string rest = url;
        string::size_type scheme = rest.find("http://");
        if(scheme != string::npos)
            rest = rest.substr(scheme + 7);

        string::size_type slash = rest.find('/');
        string hostPort;
        if(slash == string::npos)
        {
            hostPort = rest;
            path = "";
        }
        else
        {
            hostPort = rest.substr(0, slash);
            path = rest.substr(slash);
        }

        string::size_type colon = hostPort.rfind(':');
        if(colon == string::npos)
        {
            host = hostPort;
            port = 80;
        }
        else
        {
            host = hostPort.substr(0, colon);
            port = atoi(hostPort.substr(colon + 1).c_str());
            if(port <= 0)
                return false;
        }

        if(host.empty())
            return false;
        return true;
    }

    // finds "name <number>" on a non-comment line and stores the value
    bool parseCounter(const string& content, const string& name, unsigned long long& out)
    {
        istringstream in(content);
        string line;
        string prefix = name + " ";
        while(getline(in, line))
        {
            if(line.empty() || line[0] == '#')
                continue;
            if(line.compare(0, prefix.size(), prefix) != 0)
                continue;
            istringstream valueStream(line.substr(prefix.size()));
            valueStream >> out;
            if(valueStream.fail())
                return false;
            return true;
        }
        return false;
    }
    // fetches "http://host[:port][/path]" and returns the body after the
    // HTTP header separator (shared by fetchMetrics and getProtectedInterface)
    bool fetchBody(const string& url, string& content)
    {
        string host;
        int port = 0;
        string path;
        if(!parseUrl(url, host, port, path))
            return false;
        if(path.empty())
            path = "/metrics";

        int fd = socket(AF_INET, SOCK_STREAM, 0);
        if(fd < 0)
            return false;

        struct timeval timeout;
        timeout.tv_sec = 1;
        timeout.tv_usec = 0;
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));

        struct sockaddr_in addr;
        memset(&addr, 0, sizeof(addr));
        addr.sin_family = AF_INET;
        addr.sin_port = htons(port);
        if(inet_pton(AF_INET, host.c_str(), &addr.sin_addr) != 1)
        {
            close(fd);
            return false;
        }

        if(connect(fd, (struct sockaddr*)&addr, sizeof(addr)) < 0)
        {
            close(fd);
            return false;
        }

        string request = "GET " + path + " HTTP/1.0\r\nHost: " + host + "\r\nConnection: close\r\n\r\n";
        if(send(fd, request.data(), request.size(), 0) < 0)
        {
            close(fd);
            return false;
        }

        string body;
        char buf[4096];
        ssize_t n;
        while((n = recv(fd, buf, sizeof(buf) - 1, 0)) > 0)
        {
            buf[n] = 0;
            body.append(buf, (size_t)n);
        }
        close(fd);

        // split HTTP headers from the body (handle both \r\n\r\n and \n\n)
        string::size_type sep = body.find("\r\n\r\n");
        size_t sepLen = 4;
        if(sep == string::npos)
        {
            sep = body.find("\n\n");
            sepLen = 2;
        }
        if(sep == string::npos)
            return false;
        content = body.substr(sep + sepLen);
        return true;
    }

    // finds `name{interface="<iface>"} <num>` (the edge's attachment gauge)
    bool parseInterfaceGauge(const string& content, const string& name, string& iface)
    {
        istringstream in(content);
        string line;
        while(getline(in, line))
        {
            if(line.empty() || line[0] == '#')
                continue;
            string::size_type brace = line.find('{');
            if(brace == string::npos || line.compare(0, brace, name) != 0)
                continue;
            string labels = line.substr(brace);
            string::size_type eq = labels.find("interface=\"");
            if(eq == string::npos)
                continue;
            eq += string("interface=\"").size();
            string::size_type end = labels.find('"', eq);
            if(end == string::npos)
                continue;
            iface = labels.substr(eq, end - eq);
            return !iface.empty();
        }
        return false;
    }
}

string DevReaderXdp::getProtectedInterface()
{
    static string cached;
    static bool resolved = false;
    if(resolved)
        return cached;
    resolved = true;

    string url = getMetricsUrl();
    if(url.empty()) {
        // explicitly disabled: no edge awareness
        return cached;
    }
    string content;
    if(!fetchBody(url, content))
        return cached;
    string iface;
    if(parseInterfaceGauge(content, "xdp_edge_interface", iface))
        cached = iface;
    return cached;
}

bool DevReaderXdp::getAllowedAndBlocked(unsigned long long& allowedBytes,
                                        unsigned long long& blockedBytes)
{
    string content;
    if(!fetchBody(getMetricsUrl(), content))
        return false;
    unsigned long long incoming = 0, dropped = 0, droppedPackets = 0, verified = 0;
    bool ok = true;
    ok &= parseCounter(content, "minecraft_incoming_bytes", incoming);
    ok &= parseCounter(content, "minecraft_dropped_bytes", dropped);
    // keep the unused fetchMetrics signature honest for the verdict device
    ok &= parseCounter(content, "minecraft_dropped_packets", droppedPackets);
    ok &= parseCounter(content, "minecraft_verified_connections", verified);
    allowedBytes = incoming; // incoming == bytes ALLOWED through the edge
    blockedBytes = dropped;
    return ok;
}

bool DevReaderXdp::isEnabled()
{
    const char* val = getenv("XDPLOAD_METRICS");
    if(!val)
        return true; // on by default; only an explicit disable turns it off
    string s(val);
    return !disabledValue(s);
}

string DevReaderXdp::getDeviceName()
{
    const char* val = getenv("XDPLOAD_DEVICE");
    return val ? string(val) : string(DEFAULT_DEVICE);
}

string DevReaderXdp::getMetricsUrl()
{
    const char* val = getenv("XDPLOAD_METRICS");
    if(!val)
        return DEFAULT_URL; // on by default
    string s(val);
    if(disabledValue(s))
        return "";
    if(enabledValue(s))
        return DEFAULT_URL;
    return s;
}

DevReaderXdp::DevReaderXdp(const string& deviceName)
    : DevReader(deviceName)
{
    m_metricsUrl = getMetricsUrl();
    if(m_metricsUrl.empty())
        m_metricsUrl = DEFAULT_URL;
}

DevReaderXdp::~DevReaderXdp()
{
}

bool DevReaderXdp::fetchMetrics(unsigned long long& droppedBytes,
                                unsigned long long& incomingBytes,
                                unsigned long long& droppedPackets,
                                unsigned long long& verified)
{
    string content;
    if(!fetchBody(m_metricsUrl, content))
        return false;

    bool ok = true;
    ok &= parseCounter(content, "minecraft_dropped_bytes", droppedBytes);
    ok &= parseCounter(content, "minecraft_incoming_bytes", incomingBytes);
    ok &= parseCounter(content, "minecraft_dropped_packets", droppedPackets);
    ok &= parseCounter(content, "minecraft_verified_connections", verified);
    return ok;
}

void DevReaderXdp::readFromDevice(DataFrame& dataFrame)
{
    unsigned long long droppedBytes = 0;
    unsigned long long incomingBytes = 0;
    unsigned long long droppedPackets = 0;
    unsigned long long verified = 0;

    if(!fetchMetrics(droppedBytes, incomingBytes, droppedPackets, verified))
    {
        dataFrame.setValid(false);
        return;
    }

    // minecraft_incoming_bytes counts bytes ALLOWED through the edge (bytes
    // dropped by the default-deny path are counted separately as
    // dropped_bytes), so it IS the allowed total: do not subtract.
    unsigned long long allowedBytes = incomingBytes;

    dataFrame.setTotalDataIn(droppedBytes);     // blocked bytes
    dataFrame.setTotalDataOut(allowedBytes);    // allowed bytes
    dataFrame.setTotalPacketsIn(droppedPackets); // blocked packets
    dataFrame.setTotalPacketsOut(verified);     // allowed connections
    dataFrame.setTotalDropsIn(droppedPackets);  // "drops" stat shows blocked packets
    dataFrame.setTotalDropsOut(0);
    dataFrame.setValid(true);
}