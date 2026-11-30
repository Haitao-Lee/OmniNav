#include "IOUtility.h"
#include "ByteOrderConvert.hpp"
#include "EasyDataIO.h"
#include "scope_guard.hpp"

#include <QAbstractSocket>
#include <QDeadlineTimer>
#include <limits>

#include <spdlog/spdlog.h>

#include <utility>

namespace IOUtility {
    namespace {
        constexpr int kHeaderBytes = 2;
        constexpr int kMinimumPacketBytes = kHeaderBytes + 1;
        constexpr auto kMaxPayloadBytes = std::numeric_limits<uint16_t>::max() - kHeaderBytes;
        constexpr int kIoTimeoutMs = 5000;
    }

    PacketReadResult ReadAvailablePacket(QIODevice *device, EasyBuffer &buffer,
                                         nonstd::span<char> &payload) {
        payload = {};
        if (!device) return PacketReadResult::Error;
        if (device->bytesAvailable() < kHeaderBytes) return PacketReadResult::Incomplete;

        char header[kHeaderBytes];
        if (device->peek(header, kHeaderBytes) != kHeaderBytes) return PacketReadResult::Error;
        const auto length = net2loc<uint16_t>({header, header + kHeaderBytes});
        if (length < kMinimumPacketBytes) return PacketReadResult::Error;
        if (device->bytesAvailable() < length) return PacketReadResult::Incomplete;

        buffer.Ensure(length);
        if (!TryReadAll(device, buffer.Data(), length, nullptr, false)) {
            return PacketReadResult::Error;
        }
        payload = buffer.GetSpan(kHeaderBytes, length);
        return PacketReadResult::Ready;
    }

    nonstd::span<char> ReadPacket(DataStream &dataStream, EasyBuffer &buffer) {
        uint16_t packetLength = -1;
//    dataStream >> packetLength;
        { // Replace the line above.
            static thread_local char packetLengthBuf[2];
            auto ret = dataStream.readRawData(packetLengthBuf, 2);
            if (ret != 2) {
                SPDLOG_WARN("Failed to get length of packet.");
                return {};
            }
            packetLength = net2loc<uint16_t>({packetLengthBuf, packetLengthBuf + 2});
        }

        if (packetLength < kMinimumPacketBytes) return {};
        packetLength -= kHeaderBytes;
        buffer.Ensure(packetLength);
        auto ret = dataStream.readRawData(buffer.Data(), packetLength);
        if (ret != packetLength) return {};

        return buffer.GetSpan(0, packetLength);
    }

    nonstd::span<char> ReadPacket(QIODevice *device, EasyBuffer &buffer) {
        uint16_t packetLength = -1;

        // Get packet length.
        static thread_local char packetLengthBuf[2];
        auto ret = TryReadAll(device, packetLengthBuf, 2);
        if (!ret) [[unlikely]] {
            SPDLOG_WARN("Failed to get length of packet.");
            return {};
        }
        packetLength = net2loc<uint16_t>({packetLengthBuf, packetLengthBuf + 2});

        if (packetLength < kMinimumPacketBytes) return {};
        packetLength -= kHeaderBytes;
        buffer.Ensure(packetLength);
        ret = TryReadAll(device, buffer.Data(), packetLength);
        if (!ret) [[unlikely]] {
            SPDLOG_WARN("Failed to read packet.");
            return {};
        }

        return buffer.GetSpan(0, packetLength);
    }

    bool WritePacket(DataStream &dataStream, nonstd::span<const char> dataSpan) {
        static thread_local EasyBuffer buffer(1024);
        static thread_local EasyDataIO dio;

        if (dataSpan.empty() || dataSpan.size() > kMaxPayloadBytes) return false;
        auto packetLength = dataSpan.size() + kHeaderBytes;
        buffer.Ensure(packetLength);
        dio.SetBuffer(buffer.GetSpan());

        dio.Write((uint16_t) packetLength);
        dio.WriteRawBytes(dataSpan);

        return dataStream.writeRawData(buffer.Data(), dio.GetWritePos()) ==
               static_cast<int>(dio.GetWritePos());
    }

    bool WritePacket(QIODevice *device, nonstd::span<const char> dataSpan) {
        static thread_local EasyBuffer buffer(1024);
        static thread_local EasyDataIO dio;

        if (dataSpan.empty() || dataSpan.size() > kMaxPayloadBytes) return false;
        auto packetLength = dataSpan.size() + kHeaderBytes;
        buffer.Ensure(packetLength);
        dio.SetBuffer(buffer.GetSpan());

        dio.Write((uint16_t) packetLength);
        dio.WriteRawBytes(dataSpan);

        return TryWriteAll(device, buffer.Data(), dio.GetWritePos());
    }

    bool TryReadAll(QIODevice *device, char *data, size_t len, size_t *out, bool ableToWait) {
        size_t cur = 0;
        auto closer = sg::make_scope_guard([&]() { if (out) *out = cur; });
        if (!device || (!data && len != 0)) return false;
        QDeadlineTimer deadline(kIoTimeoutMs);
        while (cur != len) {
            if (device->bytesAvailable() <= 0 && ableToWait) { // TODO: When wait is unsupported, manually wait for readyRead().
                auto ok = !deadline.hasExpired() &&
                    device->waitForReadyRead(static_cast<int>(deadline.remainingTime()));
                if (!ok) [[unlikely]] {
                    SPDLOG_WARN("Failed while waiting for more data to read: {}",
                                qPrintable(device->errorString()));
                    return false;
                }
            }
            const auto ret = device->read(data + cur, len - cur);
            if (ret <= 0) [[unlikely]] {
                SPDLOG_WARN("Failed to read data from data stream: {}",
                            qPrintable(device->errorString()));
                return false;
            }
            cur += ret;
        }
        return true;
    }

    bool TryWriteAll(QIODevice *device, const char *data, size_t len, size_t *out, bool ableToWait) {
        size_t cur = 0;
        auto closer = sg::make_scope_guard([&]() { if (out) *out = cur; });
        if (!device || (!data && len != 0)) return false;
        QDeadlineTimer deadline(kIoTimeoutMs);
        while (cur != len) {
            if (device->bytesToWrite() > 0 && ableToWait) {
                auto ok = !deadline.hasExpired() &&
                    device->waitForBytesWritten(static_cast<int>(deadline.remainingTime()));
                if (!ok) [[unlikely]] {
                    SPDLOG_WARN("Failed while waiting for cur data to be written: {}",
                                qPrintable(device->errorString()));
                    return false;
                }
            }
            const auto ret = device->write(data + cur, len - cur);
            if (ret <= 0) [[unlikely]] {
                SPDLOG_WARN("Failed to write data to data stream: {}", qPrintable(device->errorString()));
                return false;
            }
            cur += ret;
        }
        return true;
    }

    void TryFlushIODevice(QIODevice *device) {
        if (auto real = dynamic_cast<QAbstractSocket *>(device)) {
            bool ret = real->flush();
            if (!ret) {
                SPDLOG_WARN("No data to send. flush() returned false.");
            }
        }
    }

    nonstd::span<char> JoinAndWrite(const std::vector<std::string> &strList, char connector, EasyBuffer &buffer) {
        static thread_local EasyDataIO dio;
        if (strList.empty()) {
            // Return an empty span instead of underflowing the separator count.
            return buffer.GetSpan(0, 0);
        }

        size_t totalLength = strList.size() - 1;
        for (const auto &str: strList) {
            totalLength += str.length();
        }
        buffer.Ensure(totalLength);
        dio.SetBuffer(buffer.GetSpan());
        for (auto iter = strList.begin(); iter != strList.end(); ++iter) {
            nonstd::span<const char> data{iter->data(), iter->data() + iter->length()};
            dio.WriteRawBytes(data);
            if (iter + 1 != strList.end()) {
                dio.Write(connector);
            }
        }
        return buffer.GetSpan(0, totalLength);
    }
}
