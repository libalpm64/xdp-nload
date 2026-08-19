/***************************************************************************
                                  dev.cpp
                             -------------------
    begin                : Wed Aug 1 2001
    copyright            : (C) 2001 - 2012 by Roland Riegel
    email                : feedback@roland-riegel.de
 ***************************************************************************/

/***************************************************************************
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 2 of the License, or     *
 *   (at your option) any later version.                                   *
 *                                                                         *
 ***************************************************************************/

#include "device.h"
#include "devreader.h"
#include "devreader-xdp.h"
#include "graph.h"
#include <iostream>
#include "setting.h"
#include "settingstore.h"
#include "window.h"
#include <fstream>      
#include <thread>       
#include <chrono>       
#include <iomanip>

using namespace std;

Device::Device(DevReader& devReader)
    : m_deviceNumber(0), m_totalNumberOfDevices(0), m_devReader(devReader)
{
}

Device::~Device()
{
}

// update the device's data
void Device::update()
{
    // read current traffic
    DataFrame dataFrame = m_devReader.getNewDataFrame();

    if(dataFrame.isValid())
    {
        // For the real interface carrying the XDP edge, the Incoming value
        // should reflect only what the edge ALLOWED through (not the raw
        // pre-drop NIC traffic). Outgoing stays the real device counter.
        if(isXdpProtected())
        {
            unsigned long long allowed = 0, blocked = 0;
            if(DevReaderXdp::getAllowedAndBlocked(allowed, blocked))
                dataFrame.setTotalDataIn(allowed);
        }

        /* Depending on the CPU architecture and the OS interface
         * used for reading the device statistics, the counts can
         * overflow. We monitor the overflows and fix them.
         */
        fixOverflows(dataFrame, m_dataFrameOld);

        m_deviceStatistics.insertDataFrame(dataFrame);

        m_deviceGraphIn.update(m_deviceStatistics.getDataInPerSecond());
        m_deviceGraphOut.update(m_deviceStatistics.getDataOutPerSecond());

        m_dataFrameOld = dataFrame;
    }
    else
    {
        m_deviceStatistics.reset();
        m_deviceGraphIn.resetTrafficData();
        m_deviceGraphOut.resetTrafficData();
    }
}

// print the device's data
void Device::print(Window& window)
{
    // if device does not exist
    if(!m_deviceStatistics.isValid())
    {
        window.print() << "Device " << m_devReader.getDeviceName() << " (" << (m_deviceNumber + 1) << "/" << m_totalNumberOfDevices << "): does not exist" << endl;
        window.print() << string(window.getWidth(), '=') << endl;
        return;
    }
    std::string interfaceName = m_devReader.getDeviceName(); // Get the interface name
    string ip4 = m_dataFrameOld.getIpV4();
    const bool isXdp = isXdpDevice();

    if(!ip4.empty())
        window.print() << "Device " << interfaceName  << " [" << ip4 << "] (" << (m_deviceNumber + 1) << "/" << m_totalNumberOfDevices << "):" << endl;
    else
        window.print() << "Device " << interfaceName  << " (" << (m_deviceNumber + 1) << "/" << m_totalNumberOfDevices << "):" << endl;
    window.print() << string(window.getWidth(), '=');
    
    if(SettingStore::get("MultipleDevices"))
    {
        // xdp: Allowed (green) is the first panel, Blocked (red) the second
        window.print() << (isXdp ? "Allowed:" : "Incoming:");
        window.print(window.getWidth() / 2) << (isXdp ? "Blocked:" : "Outgoing:") << endl;
        
        int statusY = window.getY();
        
        if(isXdp)
        {
            m_deviceGraphOut.setColorPair(GRAPH_COLOR_GREEN);
            m_deviceGraphIn.setColorPair(GRAPH_COLOR_RED);
            printStatisticsOut(window, 0, statusY);
            printStatisticsIn(window, window.getWidth() / 2, statusY);
        }
        else
        {
            m_deviceGraphIn.setColorPair(GRAPH_COLOR_DEFAULT);
            m_deviceGraphOut.setColorPair(GRAPH_COLOR_DEFAULT);
            printStatisticsIn(window, 0, statusY);
            printStatisticsOut(window, window.getWidth() / 2, statusY);
        }
        
        window.print() << endl;
    }
    else
    {
        // xdp: Allowed (green, Out data) on top, Blocked (red, In data) below
        if(isXdp)
        {
            window.print() << "Allowed:" << endl;

            m_deviceGraphOut.setNumOfBars(window.getWidth() * 2 / 3);
            m_deviceGraphOut.setHeightOfBars((window.getHeight() - window.getY() - 1) / 2);
            m_deviceGraphOut.setMaxDeflection(xdpGraphCeiling(m_deviceStatistics.getDataOutPerSecond()));
            m_deviceGraphOut.setColorPair(GRAPH_COLOR_GREEN);
            m_deviceGraphOut.print(window, 0, window.getY());

            printStatisticsOut(window, window.getWidth() * 2 / 3 + 2, window.getY() - 5);

            window.print() << "Blocked:" << endl;

            m_deviceGraphIn.setNumOfBars(window.getWidth() * 2 / 3);
            m_deviceGraphIn.setHeightOfBars(window.getHeight() - window.getY());
            m_deviceGraphIn.setMaxDeflection(xdpGraphCeiling(m_deviceStatistics.getDataInPerSecond()));
            m_deviceGraphIn.setColorPair(GRAPH_COLOR_RED);
            m_deviceGraphIn.print(window, 0, window.getY());

            printStatisticsIn(window, window.getWidth() * 2 / 3 + 2, window.getY() - 4);
        }
        else
        {
            window.print() << "Incoming:" << endl;

            m_deviceGraphIn.setNumOfBars(window.getWidth() * 2 / 3);
            m_deviceGraphIn.setHeightOfBars((window.getHeight() - window.getY() - 1) / 2);
            m_deviceGraphIn.setMaxDeflection((unsigned long long) SettingStore::get("BarMaxIn") * 1024 / 8);
            m_deviceGraphIn.setColorPair(GRAPH_COLOR_DEFAULT);
            m_deviceGraphIn.print(window, 0, window.getY());

            printStatisticsIn(window, window.getWidth() * 2 / 3 + 2, window.getY() - 5);
            window.print() << "Outgoing:" << endl;

            m_deviceGraphOut.setNumOfBars(window.getWidth() * 2 / 3);
            m_deviceGraphOut.setHeightOfBars(window.getHeight() - window.getY());
            m_deviceGraphOut.setMaxDeflection((unsigned long long) SettingStore::get("BarMaxOut") * 1024 / 8);
            m_deviceGraphOut.setColorPair(GRAPH_COLOR_DEFAULT);
            m_deviceGraphOut.print(window, 0, window.getY());

            printStatisticsOut(window, window.getWidth() * 2 / 3 + 2, window.getY() - 4);
        }
    }
}

// full-scale (bytes/s) for the xdp graphs: scale to the live rate so even a
// low amount of blocked/allowed traffic produces visible bars, with a floor
// so an idle graph is still legible
unsigned long long Device::xdpGraphCeiling(unsigned long long rateBytesPerSecond)
{
    unsigned long long ceiling = rateBytesPerSecond * 2;
    if(ceiling < 8 * 1024)
        ceiling = 8 * 1024; // ~64 kbit/s floor
    return ceiling;
}

void Device::setDeviceNumber(int deviceNumber)
{
    m_deviceNumber = deviceNumber;
}

void Device::setTotalNumberOfDevices(int totalNumberOfDevices)
{
    m_totalNumberOfDevices = totalNumberOfDevices;
}

void Device::fixOverflows(DataFrame& dataFrame, const DataFrame& dataFrameOld)
{
    if(!dataFrame.isValid() || !dataFrameOld.isValid())
        return;

    dataFrame.setTotalDataIn(fixOverflow(dataFrame.getTotalDataIn(), dataFrameOld.getTotalDataIn()));
    dataFrame.setTotalDataOut(fixOverflow(dataFrame.getTotalDataOut(), dataFrameOld.getTotalDataOut()));
    dataFrame.setTotalPacketsIn(fixOverflow(dataFrame.getTotalPacketsIn(), dataFrameOld.getTotalPacketsIn()));
    dataFrame.setTotalPacketsOut(fixOverflow(dataFrame.getTotalPacketsOut(), dataFrameOld.getTotalPacketsOut()));
    dataFrame.setTotalErrorsIn(fixOverflow(dataFrame.getTotalErrorsIn(), dataFrameOld.getTotalErrorsIn()));
    dataFrame.setTotalErrorsOut(fixOverflow(dataFrame.getTotalErrorsOut(), dataFrameOld.getTotalErrorsOut()));
    dataFrame.setTotalDropsIn(fixOverflow(dataFrame.getTotalDropsIn(), dataFrameOld.getTotalDropsIn()));
    dataFrame.setTotalDropsOut(fixOverflow(dataFrame.getTotalDropsOut(), dataFrameOld.getTotalDropsOut()));
}

unsigned long long Device::fixOverflow(unsigned long long value, unsigned long long valueOld)
{
    if(value > 0xffffffffULL)
        return value;

    if(value < (valueOld & 0xffffffffULL))
    {
        valueOld += 0x100000000ULL;
    }

    valueOld &= 0xffffffff00000000ULL;
    value |= valueOld;
    return value;
}

void Device::printTrafficValue(Window& window, int x, int y, const std::string& description, unsigned long long value)
{
    Statistics::dataUnit trafficFormat = (Statistics::dataUnit) ((int) SettingStore::get("TrafficFormat"));

    string unitString = Statistics::getUnitString(trafficFormat, value);
    float unitFactor = Statistics::getUnitFactor(trafficFormat, value);

    window.print(x, y) << fixed << setprecision(2) << description << ": " << ((float) value / unitFactor) << " " << unitString << "/s" << endl;
}

void Device::printDataValue(Window& window, int x, int y, const std::string& description, unsigned long long value, bool applyUnitConversion)
{
    Statistics::dataUnit dataFormat = (Statistics::dataUnit) ((int) SettingStore::get("DataFormat"));

    string unitString = Statistics::getUnitString(dataFormat, value);
    float unitFactor = Statistics::getUnitFactor(dataFormat, value);

    float convertedValue = (float)value / unitFactor;

    window.print(x, y) << fixed << setprecision(2) << description << ": " << convertedValue << " " << unitString << endl;
}


double getTrafficMbps(const string& interfaceName) {
    const string path = "/sys/class/net/" + interfaceName + "/statistics/";

    ifstream rxFile(path + "rx_bytes");

    if (!rxFile.is_open()) {
        cerr << "Failed to open interface statistics files." << endl;
        return -1.0; // Return a double value indicating error
    }

    unsigned long long rxBytesBefore = 0, rxBytesAfter = 0;
    rxFile >> rxBytesBefore;

    rxFile.close();
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    rxFile.open(path + "rx_bytes");

    if (!rxFile.is_open()) {
        cerr << "Failed to open interface statistics files." << endl;
        return -1.0;
    }

    rxFile >> rxBytesAfter;
    rxFile.close();

    double receivedBytes = rxBytesAfter - rxBytesBefore;
    double rxMbps = receivedBytes * 8.0 / (1024 * 1024); // Convert bytes to bits and then to Mbps

    return rxMbps;
}

std::string Device::determineTrafficStatus(unsigned long long dataInPerSecond) {
    // Base the verdict on the traffic actually shown (for the XDP-protected
    // interface this is the ALLOWED rate, not the dirty pre-drop rx).
    double traffic_in_mbps = dataInPerSecond * 8.0 / (1024 * 1024);
    
    if (traffic_in_mbps > 50) {
      return "Under Attack";
    } else {
        return "Excellent";
    }
} 

void Device::printStatisticsIn(Window& window, int x, int y) {
    printTrafficValue(window, x, y, "Curr", m_deviceStatistics.getDataInPerSecond());
    printTrafficValue(window, x, y + 1, "Avg", m_deviceStatistics.getDataInAverage());
    if(isXdpDevice())
    {
        // separate lines so both totals render in full even in the narrow
        // stats column; Min/Max are dropped because xdp has no rate history
        printDataValue(window, x, y + 2, "Blocked", m_dataFrameOld.getTotalDataIn(), true);
        printDataValue(window, x, y + 3, "Allowed", m_dataFrameOld.getTotalDataOut(), true);
    }
    else
    {
        printTrafficValue(window, x, y + 2, "Min", m_deviceStatistics.getDataInMin());
        printTrafficValue(window, x, y + 3, "Max", m_deviceStatistics.getDataInMax());
        std::string inStatus = determineTrafficStatus(m_deviceStatistics.getDataInPerSecond());
        window.print(x, y + 4) << "In Status: " << inStatus << endl;
    }
}

void Device::printStatisticsOut(Window& window, int x, int y)
{
    printTrafficValue(window, x, y, "Curr", m_deviceStatistics.getDataOutPerSecond());
    printTrafficValue(window, x, y + 1, "Avg", m_deviceStatistics.getDataOutAverage());
    if(isXdpDevice())
    {
        printDataValue(window, x, y + 2, "Blocked", m_dataFrameOld.getTotalDataIn(), true);
        printDataValue(window, x, y + 3, "Allowed", m_dataFrameOld.getTotalDataOut(), true);
    }
    else
    {
        printTrafficValue(window, x, y + 2, "Min", m_deviceStatistics.getDataOutMin());
        printTrafficValue(window, x, y + 3, "Max", m_deviceStatistics.getDataOutMax());
        std::string inStatus = determineTrafficStatus(m_deviceStatistics.getDataOutPerSecond());
        window.print(x, y + 4) << "Out Status: " << inStatus << endl;
    }
}

bool Device::isXdpDevice() const
{
    // the dedicated verdict device (fake "xdp" entry) renders Allowed/Blocked
    return m_devReader.getDeviceName() == DevReaderXdp::getDeviceName();
}

bool Device::isXdpProtected() const
{
    const std::string name = m_devReader.getDeviceName();
    const std::string protectedIface = DevReaderXdp::getProtectedInterface();
    return !protectedIface.empty() && name == protectedIface;
}
