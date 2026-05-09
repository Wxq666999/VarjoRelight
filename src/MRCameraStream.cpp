// Copyright 2022 Varjo Technologies Oy. All rights reserved.

#include "MRCameraStream.hpp"

#include <functional>

MRCameraStream::MRCameraStream(varjo_Session* session, varjo_ChannelFlag channels, varjo_StreamType streamType)
    : m_session(session)
    , m_channels(channels)
    , m_streamType(streamType)
    , m_dataStreamer(m_session, std::bind(&MRCameraStream::onFrameReceived, this, std::placeholders::_1))
{
    switch (m_streamType) {
        case varjo_StreamType_DistortedColor:
            m_textureFormat = varjo_TextureFormat_NV12;
            break;
        case varjo_StreamType_EnvironmentCubemap:
            m_textureFormat = varjo_TextureFormat_RGBA16_FLOAT;
            break;
        case varjo_StreamType_EyeCamera:
            m_textureFormat = varjo_TextureFormat_Y8_UNORM;
            break;
        default:
            m_textureFormat = varjo_TextureFormat_INVALID;
            break;
    };
}


std::optional<varjo_StreamConfig> MRCameraStream::getConfig() const { return m_dataStreamer.getConfig(m_streamType); }

void MRCameraStream::startStream() { m_dataStreamer.startDataStream(m_streamType, m_textureFormat, m_channels); }

void MRCameraStream::stopStream() { m_dataStreamer.stopDataStream(m_streamType, m_textureFormat); }

bool MRCameraStream::getNextFrame(Frame& frame, varjo_ChannelIndex channelIndex)
{
    std::lock_guard<std::mutex> lock(m_frameMutex);
    auto& frameQueue = m_frames[static_cast<size_t>(channelIndex)];

    discardOldFrames(frameQueue);
    if (frameQueue.empty()) {
        return false;
    }

    // Pop first frame from queue
    frame = frameQueue.front();
    // frameQueue.erase(frameQueue.begin());
    return true;
}

bool MRCameraStream::getLatestFrame(Frame& frame, varjo_ChannelIndex channelIndex, bool keepLatest)
{
    std::lock_guard<std::mutex> lock(m_frameMutex);
    auto& frameQueue = m_frames[static_cast<size_t>(channelIndex)];

    const auto now = varjo_GetCurrentTime(m_session);

    auto it = frameQueue.begin();
    while (it != frameQueue.end()) {
        if (now - it->metadata.timestamp <= c_maximumCameraFrameAge) {
            break;
        }
        ++it;
    }
    if (it == frameQueue.end()) {
        return false;
    }
    frame = std::move(frameQueue.back());
    frameQueue.clear();

    return true;
}

void MRCameraStream::onFrameReceived(const Frame& frame)
{
    std::lock_guard<std::mutex> lock(m_frameMutex);
    auto& frameQueue = m_frames[static_cast<size_t>(frame.metadata.channelIndex)];

    // Discard old frames so that queue won't grow too big if application is not polling frames
    discardOldFrames(frameQueue);
    frameQueue.emplace_back(frame);
}

void MRCameraStream::discardOldFrames(std::vector<Frame>& queue) const
{
    const auto now = varjo_GetCurrentTime(m_session);

    auto it = queue.begin();
    while (it != queue.end()) {
        if (now - it->metadata.timestamp <= c_maximumCameraFrameAge) {
            break;
        }

        ++it;
    }

    queue.erase(queue.begin(), it); // TODO: wxq每轮都会首先从vector中erase掉过时的frame，这合理吗？
}

void MRCameraStream::requestSnapshot() { m_dataStreamer.requestSnapshot(varjo_StreamType_EyeCamera, varjo_TextureFormat_Y8_UNORM); }
