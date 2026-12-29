#include "engine/bink_video_engine.hpp"

#include "assets/game_data.hpp"
#include "assets/vfs.hpp"

#include <GLES3/gl3.h>
#include <aaudio/AAudio.h>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/error.h>
#include <libavutil/imgutils.h>
#include <libavutil/mem.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
}

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace tod {
namespace {

constexpr char kMoviePath[] = "cutscene/intro_vignette_pc_lores.bik";
constexpr int kIoBufferSize = 64 * 1024;
constexpr std::uint64_t kMaxVideoPixels = 3840ULL * 2160ULL;

struct SourceReader {
    std::unique_ptr<assets::ByteSource> source;
    std::uint64_t position = 0;
};

constexpr int kAudioSampleRate = 48000;
constexpr int kAudioChannelCount = 2;

class AudioRingBuffer final {
public:
    static constexpr std::uint64_t kCapacityFrames = 1U << 18U;

    std::size_t write(const float* input, std::size_t frames) noexcept {
        if (!input || frames == 0) return 0;
        const std::uint64_t writeAt = writeFrame_.load(std::memory_order_relaxed);
        const std::uint64_t readAt = readFrame_.load(std::memory_order_acquire);
        const std::uint64_t pending = writeAt >= readAt ? writeAt - readAt : 0;
        const std::uint64_t freeFrames = pending >= kCapacityFrames
            ? 0 : kCapacityFrames - pending;
        const std::size_t count = static_cast<std::size_t>(
            std::min<std::uint64_t>(frames, freeFrames));
        for (std::size_t i = 0; i < count; ++i) {
            const std::size_t slot = static_cast<std::size_t>(
                (writeAt + i) & (kCapacityFrames - 1U)) * kAudioChannelCount;
            samples_[slot] = input[i * kAudioChannelCount];
            samples_[slot + 1U] = input[i * kAudioChannelCount + 1U];
        }
        writeFrame_.store(writeAt + count, std::memory_order_release);
        return count;
    }

    void read(float* output, std::size_t frames) noexcept {
        if (!output || frames == 0) return;
        const std::uint64_t readAt = readFrame_.load(std::memory_order_relaxed);
        const std::uint64_t writeAt = writeFrame_.load(std::memory_order_acquire);
        const std::uint64_t pending = writeAt >= readAt ? writeAt - readAt : 0;
        const std::size_t count = static_cast<std::size_t>(
            std::min<std::uint64_t>(frames, pending));
        for (std::size_t i = 0; i < count; ++i) {
            const std::size_t slot = static_cast<std::size_t>(
                (readAt + i) & (kCapacityFrames - 1U)) * kAudioChannelCount;
            output[i * kAudioChannelCount] = samples_[slot];
            output[i * kAudioChannelCount + 1U] = samples_[slot + 1U];
        }
        if (count < frames) {
            std::fill(output + count * kAudioChannelCount,
                      output + frames * kAudioChannelCount, 0.0F);
        }
        readFrame_.store(readAt + count, std::memory_order_release);
    }

private:
    std::array<float, kCapacityFrames * kAudioChannelCount> samples_{};
    std::atomic<std::uint64_t> readFrame_{0};
    std::atomic<std::uint64_t> writeFrame_{0};
};

int readSource(void* opaque, std::uint8_t* buffer, int bufferSize) {
    auto* reader = static_cast<SourceReader*>(opaque);
    if (!reader || !reader->source || !buffer || bufferSize <= 0) {
        return AVERROR(EINVAL);
    }
    const auto total = reader->source->size();
    if (reader->position >= total) return AVERROR_EOF;
    const auto count = static_cast<std::size_t>(
        std::min<std::uint64_t>(static_cast<std::uint64_t>(bufferSize),
                                total - reader->position));
    if (!reader->source->readAt(reader->position, buffer, count)) {
        return AVERROR(EIO);
    }
    reader->position += count;
    return static_cast<int>(count);
}

std::int64_t seekSource(void* opaque, std::int64_t offset, int whence) {
    auto* reader = static_cast<SourceReader*>(opaque);
    if (!reader || !reader->source) return AVERROR(EINVAL);
    if ((whence & AVSEEK_SIZE) == AVSEEK_SIZE) {
        const auto size = reader->source->size();
        return size > static_cast<std::uint64_t>(
                          std::numeric_limits<std::int64_t>::max())
            ? AVERROR(EOVERFLOW) : static_cast<std::int64_t>(size);
    }

    whence &= ~AVSEEK_FORCE;
    std::int64_t base = 0;
    if (whence == SEEK_SET) {
        base = 0;
    } else if (whence == SEEK_CUR) {
        if (reader->position > static_cast<std::uint64_t>(
                                   std::numeric_limits<std::int64_t>::max())) {
            return AVERROR(EOVERFLOW);
        }
        base = static_cast<std::int64_t>(reader->position);
    } else if (whence == SEEK_END) {
        const auto size = reader->source->size();
        if (size > static_cast<std::uint64_t>(
                       std::numeric_limits<std::int64_t>::max())) {
            return AVERROR(EOVERFLOW);
        }
        base = static_cast<std::int64_t>(size);
    } else {
        return AVERROR(EINVAL);
    }

    if ((offset > 0 && base > std::numeric_limits<std::int64_t>::max() - offset)
        || (offset < 0 && base < std::numeric_limits<std::int64_t>::min() - offset)) {
        return AVERROR(EOVERFLOW);
    }
    const auto target = base + offset;
    const auto size = reader->source->size();
    if (target < 0 || static_cast<std::uint64_t>(target) > size) {
        return AVERROR(EINVAL);
    }
    reader->position = static_cast<std::uint64_t>(target);
    return target;
}

std::string ffmpegError(int error) {
    char message[AV_ERROR_MAX_STRING_SIZE]{};
    av_strerror(error, message, sizeof(message));
    return message;
}

GLuint compileShader(GLenum type, const char* source, std::string& error) {
    const GLuint shader = glCreateShader(type);
    if (!shader) {
        error = "glCreateShader failed";
        return 0;
    }
    glShaderSource(shader, 1, &source, nullptr);
    glCompileShader(shader);
    GLint compiled = GL_FALSE;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &compiled);
    if (compiled != GL_TRUE) {
        char log[768]{};
        glGetShaderInfoLog(shader, sizeof(log), nullptr, log);
        error.assign(log);
        glDeleteShader(shader);
        return 0;
    }
    return shader;
}

class BinkVideoEngine final : public Engine {
public:
    explicit BinkVideoEngine(std::unique_ptr<assets::ByteSource> source)
        : reader_{std::move(source), 0} {}

    ~BinkVideoEngine() override {
        closeDecoder();
        abandonGraphics();
    }

    bool openDecoder(std::string& error) {
        if (!reader_.source || reader_.source->size() < 44) {
            error = "BINK_FILE_MISSING_OR_TOO_SMALL";
            return false;
        }

        auto* ioBuffer = static_cast<unsigned char*>(av_malloc(kIoBufferSize));
        if (!ioBuffer) {
            error = "BINK_AVIO_BUFFER_ALLOCATION_FAILED";
            return false;
        }
        io_ = avio_alloc_context(ioBuffer, kIoBufferSize, 0, &reader_,
                                 &readSource, nullptr, &seekSource);
        if (!io_) {
            av_free(ioBuffer);
            error = "BINK_AVIO_CONTEXT_ALLOCATION_FAILED";
            return false;
        }

        format_ = avformat_alloc_context();
        if (!format_) {
            error = "BINK_FORMAT_CONTEXT_ALLOCATION_FAILED";
            return false;
        }
        format_->pb = io_;
        format_->flags |= AVFMT_FLAG_CUSTOM_IO;

        int result = avformat_open_input(&format_, nullptr, nullptr, nullptr);
        if (result < 0) {
            error = "BINK_OPEN_FAILED: " + ffmpegError(result);
            return false;
        }
        result = avformat_find_stream_info(format_, nullptr);
        if (result < 0) {
            error = "BINK_STREAM_INFO_FAILED: " + ffmpegError(result);
            return false;
        }

        for (unsigned int i = 0; i < format_->nb_streams; ++i) {
            AVStream* stream = format_->streams[i];
            if (stream && stream->codecpar
                && stream->codecpar->codec_type == AVMEDIA_TYPE_VIDEO) {
                videoStream_ = static_cast<int>(i);
                break;
            }
        }
        if (videoStream_ < 0) {
            error = "BINK_VIDEO_STREAM_NOT_FOUND";
            return false;
        }

        AVStream* stream = format_->streams[videoStream_];
        if (stream->codecpar->codec_id == AV_CODEC_ID_NONE) {
            error = "BINK2_VIDEO_NOT_SUPPORTED_BY_FFMPEG";
            return false;
        }
        if (stream->codecpar->codec_id != AV_CODEC_ID_BINKVIDEO) {
            error = "UNEXPECTED_VIDEO_CODEC";
            return false;
        }

        const AVCodec* decoder = avcodec_find_decoder(stream->codecpar->codec_id);
        if (!decoder) {
            error = "BINK1_DECODER_NOT_BUILT_INTO_RUNTIME";
            return false;
        }
        codec_ = avcodec_alloc_context3(decoder);
        if (!codec_) {
            error = "BINK_CODEC_CONTEXT_ALLOCATION_FAILED";
            return false;
        }
        result = avcodec_parameters_to_context(codec_, stream->codecpar);
        if (result < 0) {
            error = "BINK_CODEC_PARAMETERS_FAILED: " + ffmpegError(result);
            return false;
        }
        codec_->thread_count = 2;
        result = avcodec_open2(codec_, decoder, nullptr);
        if (result < 0) {
            error = "BINK_DECODER_OPEN_FAILED: " + ffmpegError(result);
            return false;
        }

        if (codec_->width <= 0 || codec_->height <= 0
            || static_cast<std::uint64_t>(codec_->width)
                   * static_cast<std::uint64_t>(codec_->height) > kMaxVideoPixels) {
            error = "BINK_VIDEO_DIMENSIONS_OUT_OF_SAFE_RANGE";
            return false;
        }

        frame_ = av_frame_alloc();
        packet_ = av_packet_alloc();
        if (!frame_ || !packet_) {
            error = "BINK_FRAME_PACKET_ALLOCATION_FAILED";
            return false;
        }

        const AVRational rate = stream->avg_frame_rate.num > 0
            ? stream->avg_frame_rate : stream->r_frame_rate;
        if (rate.num > 0 && rate.den > 0) {
            const double value = av_q2d(rate);
            if (std::isfinite(value) && value >= 1.0 && value <= 120.0) {
                frameDuration_ = 1.0 / value;
            }
        }
        frameCount_ = stream->nb_frames > 0
            ? static_cast<std::uint64_t>(stream->nb_frames) : 0;
        width_ = codec_->width;
        height_ = codec_->height;
        decoderReady_ = true;
        const bool audioOpened = openAudioDecoder();
        status_ = audioOpened
            ? "BINK1_DECODER_READY | BINK_AUDIO_READY"
            : "BINK1_DECODER_READY | VIDEO_ONLY: " + audioStatus_;
        return true;
    }

    bool openAudioDecoder() {
        for (unsigned int i = 0; i < format_->nb_streams; ++i) {
            AVStream* stream = format_->streams[i];
            if (!stream || !stream->codecpar
                || stream->codecpar->codec_type != AVMEDIA_TYPE_AUDIO) {
                continue;
            }

            const AVCodec* decoder = avcodec_find_decoder(stream->codecpar->codec_id);
            if (!decoder) continue;

            audioCodec_ = avcodec_alloc_context3(decoder);
            if (!audioCodec_) {
                audioStatus_ = "AUDIO_CODEC_CONTEXT_ALLOCATION_FAILED";
                return false;
            }
            int result = avcodec_parameters_to_context(audioCodec_, stream->codecpar);
            if (result < 0) {
                audioStatus_ = "AUDIO_CODEC_PARAMETERS_FAILED: " + ffmpegError(result);
                return false;
            }
            audioCodec_->thread_count = 1;
            result = avcodec_open2(audioCodec_, decoder, nullptr);
            if (result < 0) {
                audioStatus_ = "AUDIO_DECODER_OPEN_FAILED: " + ffmpegError(result);
                return false;
            }
            if (audioCodec_->sample_rate <= 0
                || audioCodec_->sample_fmt == AV_SAMPLE_FMT_NONE) {
                audioStatus_ = "AUDIO_STREAM_FORMAT_INVALID";
                return false;
            }

            AVChannelLayout inputLayout{};
            if (audioCodec_->ch_layout.nb_channels > 0) {
                result = av_channel_layout_copy(&inputLayout, &audioCodec_->ch_layout);
                if (result < 0) {
                    audioStatus_ = "AUDIO_CHANNEL_LAYOUT_COPY_FAILED";
                    return false;
                }
            } else {
                av_channel_layout_default(&inputLayout, 2);
            }
            AVChannelLayout outputLayout = AV_CHANNEL_LAYOUT_STEREO;
            result = swr_alloc_set_opts2(
                &audioResampler_,
                &outputLayout, AV_SAMPLE_FMT_FLT, kAudioSampleRate,
                &inputLayout, audioCodec_->sample_fmt, audioCodec_->sample_rate,
                0, nullptr);
            av_channel_layout_uninit(&inputLayout);
            if (result < 0 || !audioResampler_) {
                audioStatus_ = "AUDIO_RESAMPLER_CREATE_FAILED";
                return false;
            }
            result = swr_init(audioResampler_);
            if (result < 0) {
                audioStatus_ = "AUDIO_RESAMPLER_INIT_FAILED: " + ffmpegError(result);
                return false;
            }

            audioFrame_ = av_frame_alloc();
            if (!audioFrame_) {
                audioStatus_ = "AUDIO_FRAME_ALLOCATION_FAILED";
                return false;
            }
            if (!openAudioOutput()) return false;

            audioStreamIndex_ = static_cast<int>(i);
            audioEnabled_ = true;
            audioStatus_ = "AAUDIO_48KHZ_STEREO_FLOAT";
            return true;
        }

        audioStatus_ = "BINK_AUDIO_STREAM_NOT_FOUND_OR_DECODER_UNAVAILABLE";
        return false;
    }

    bool openAudioOutput() {
        AAudioStreamBuilder* builder = nullptr;
        aaudio_result_t result = AAudio_createStreamBuilder(&builder);
        if (result != AAUDIO_OK || !builder) {
            audioStatus_ = "AAUDIO_BUILDER_FAILED_" + std::to_string(result);
            return false;
        }

        AAudioStreamBuilder_setDirection(builder, AAUDIO_DIRECTION_OUTPUT);
        AAudioStreamBuilder_setSharingMode(builder, AAUDIO_SHARING_MODE_SHARED);
        AAudioStreamBuilder_setPerformanceMode(builder, AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
        AAudioStreamBuilder_setUsage(builder, AAUDIO_USAGE_MEDIA);
        AAudioStreamBuilder_setContentType(builder, AAUDIO_CONTENT_TYPE_MOVIE);
        AAudioStreamBuilder_setFormat(builder, AAUDIO_FORMAT_PCM_FLOAT);
        AAudioStreamBuilder_setChannelCount(builder, kAudioChannelCount);
        AAudioStreamBuilder_setSampleRate(builder, kAudioSampleRate);
        AAudioStreamBuilder_setDataCallback(
            builder, &BinkVideoEngine::audioDataCallback, this);

        result = AAudioStreamBuilder_openStream(builder, &audioStream_);
        AAudioStreamBuilder_delete(builder);
        if (result != AAUDIO_OK || !audioStream_) {
            audioStatus_ = "AAUDIO_OPEN_FAILED_" + std::to_string(result);
            audioStream_ = nullptr;
            return false;
        }

        if (AAudioStream_getFormat(audioStream_) != AAUDIO_FORMAT_PCM_FLOAT
            || AAudioStream_getChannelCount(audioStream_) != kAudioChannelCount
            || AAudioStream_getSampleRate(audioStream_) != kAudioSampleRate) {
            audioStatus_ = "AAUDIO_UNEXPECTED_OUTPUT_FORMAT";
            AAudioStream_close(audioStream_);
            audioStream_ = nullptr;
            return false;
        }
        return true;
    }

    bool createGraphics() noexcept override {
        graphicsError_.clear();
        static constexpr char vertexSource[] = R"(#version 300 es
precision highp float;
out vec2 vUv;
void main() {
    vec2 p;
    if (gl_VertexID == 0) p = vec2(-1.0, -1.0);
    else if (gl_VertexID == 1) p = vec2(3.0, -1.0);
    else p = vec2(-1.0, 3.0);
    vUv = vec2(p.x * 0.5 + 0.5, 0.5 - p.y * 0.5);
    gl_Position = vec4(p, 0.0, 1.0);
}
)";
        static constexpr char fragmentSource[] = R"(#version 300 es
precision highp float;
in vec2 vUv;
uniform sampler2D uFrame;
out vec4 outColor;
void main() {
    outColor = texture(uFrame, vUv);
}
)";
        std::string error;
        const GLuint vertex = compileShader(GL_VERTEX_SHADER, vertexSource, error);
        if (!vertex) {
            graphicsError_ = "BINK_VERTEX_SHADER_FAILED: " + error;
            return false;
        }
        const GLuint fragment = compileShader(GL_FRAGMENT_SHADER, fragmentSource, error);
        if (!fragment) {
            glDeleteShader(vertex);
            graphicsError_ = "BINK_FRAGMENT_SHADER_FAILED: " + error;
            return false;
        }

        program_ = glCreateProgram();
        if (!program_) {
            glDeleteShader(vertex);
            glDeleteShader(fragment);
            graphicsError_ = "BINK_PROGRAM_CREATE_FAILED";
            return false;
        }
        glAttachShader(program_, vertex);
        glAttachShader(program_, fragment);
        glLinkProgram(program_);
        glDeleteShader(vertex);
        glDeleteShader(fragment);

        GLint linked = GL_FALSE;
        glGetProgramiv(program_, GL_LINK_STATUS, &linked);
        if (linked != GL_TRUE) {
            char log[768]{};
            glGetProgramInfoLog(program_, sizeof(log), nullptr, log);
            graphicsError_ = "BINK_PROGRAM_LINK_FAILED: ";
            graphicsError_ += log;
            glDeleteProgram(program_);
            program_ = 0;
            return false;
        }

        samplerLocation_ = glGetUniformLocation(program_, "uFrame");
        glGenTextures(1, &texture_);
        if (!texture_) {
            graphicsError_ = "BINK_TEXTURE_CREATE_FAILED";
            glDeleteProgram(program_);
            program_ = 0;
            return false;
        }
        glBindTexture(GL_TEXTURE_2D, texture_);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glBindTexture(GL_TEXTURE_2D, 0);
        glGenVertexArrays(1, &vao_);
        if (!vao_) {
            graphicsError_ = "BINK_VAO_CREATE_FAILED";
            abandonGraphics();
            return false;
        }
        status_ = audioEnabled_
            ? "BINK1_VIDEO_PLAYER_READY | AUDIO_READY"
            : "BINK1_VIDEO_PLAYER_READY | VIDEO_ONLY: " + audioStatus_;
        return true;
    }

    const char* graphicsError() const noexcept override {
        return graphicsError_.empty() ? "BINK_GRAPHICS_CREATE_FAILED"
                                      : graphicsError_.c_str();
    }

    const char* diagnostics() const noexcept override {
        return status_.c_str();
    }

    void resize(int width, int height) noexcept override {
        screenWidth_ = std::max(1, width);
        screenHeight_ = std::max(1, height);
        updateViewport();
    }

    void render(FrameTime time) noexcept override {
        glClearColor(0.0F, 0.0F, 0.0F, 1.0F);
        glClear(GL_COLOR_BUFFER_BIT);

        if (!decoderReady_ || !program_ || !texture_) return;

        if (!uploaded_) {
            if (decodeNextFrame()) {
                uploadFrame();
                startAudioOutput();
            }
        } else if (!finished_) {
            accumulator_ += std::max(0.0, std::min(time.deltaSeconds, 0.25));
            int decoded = 0;
            while (accumulator_ >= frameDuration_ && decoded < 3 && !finished_) {
                accumulator_ -= frameDuration_;
                if (decodeNextFrame()) {
                    uploadFrame();
                    ++decoded;
                }
            }
        }

        if (!uploaded_) return;
        updateViewport();
        glUseProgram(program_);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, texture_);
        glUniform1i(samplerLocation_, 0);
        glBindVertexArray(vao_);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        glBindVertexArray(0);
        glBindTexture(GL_TEXTURE_2D, 0);
    }

    void abandonGraphics() noexcept override {
        if (vao_) glDeleteVertexArrays(1, &vao_);
        if (texture_) glDeleteTextures(1, &texture_);
        if (program_) glDeleteProgram(program_);
        vao_ = 0;
        texture_ = 0;
        program_ = 0;
        samplerLocation_ = -1;
        uploaded_ = false;
    }

private:
    static aaudio_data_callback_result_t audioDataCallback(
        AAudioStream*, void* userData, void* audioData, std::int32_t numFrames) {
        auto* self = static_cast<BinkVideoEngine*>(userData);
        if (!self || !audioData || numFrames <= 0) {
            return AAUDIO_CALLBACK_RESULT_STOP;
        }
        self->audioRing_.read(
            static_cast<float*>(audioData), static_cast<std::size_t>(numFrames));
        return AAUDIO_CALLBACK_RESULT_CONTINUE;
    }

    void startAudioOutput() noexcept {
        if (!audioStream_ || audioStarted_) return;
        const aaudio_result_t result = AAudioStream_requestStart(audioStream_);
        if (result == AAUDIO_OK) {
            audioStarted_ = true;
        } else {
            audioStatus_ = "AAUDIO_START_FAILED_" + std::to_string(result);
            audioEnabled_ = false;
        }
    }

    bool drainAudioFrames() noexcept {
        if (!audioEnabled_ || !audioCodec_ || !audioFrame_ || !audioResampler_) {
            return false;
        }
        for (;;) {
            const int result = avcodec_receive_frame(audioCodec_, audioFrame_);
            if (result == AVERROR(EAGAIN) || result == AVERROR_EOF) return true;
            if (result < 0) {
                audioStatus_ = "BINK_AUDIO_DECODE_FAILED: " + ffmpegError(result);
                audioEnabled_ = false;
                return false;
            }

            const std::int64_t delayed = swr_get_delay(
                audioResampler_, audioCodec_->sample_rate);
            const std::int64_t capacity64 = av_rescale_rnd(
                delayed + audioFrame_->nb_samples,
                kAudioSampleRate, audioCodec_->sample_rate, AV_ROUND_UP);
            if (capacity64 <= 0 || capacity64 > 1'048'576) {
                audioStatus_ = "BINK_AUDIO_FRAME_TOO_LARGE";
                audioEnabled_ = false;
                av_frame_unref(audioFrame_);
                return false;
            }

            try {
                audioPcm_.resize(static_cast<std::size_t>(capacity64)
                                 * kAudioChannelCount);
            } catch (...) {
                audioStatus_ = "BINK_AUDIO_BUFFER_ALLOCATION_FAILED";
                audioEnabled_ = false;
                av_frame_unref(audioFrame_);
                return false;
            }

            std::uint8_t* output[] = {
                reinterpret_cast<std::uint8_t*>(audioPcm_.data())
            };
            const auto* input = const_cast<const std::uint8_t**>(
                audioFrame_->extended_data);
            const int converted = swr_convert(
                audioResampler_, output, static_cast<int>(capacity64),
                input, audioFrame_->nb_samples);
            av_frame_unref(audioFrame_);
            if (converted < 0) {
                audioStatus_ = "BINK_AUDIO_RESAMPLE_FAILED: " + ffmpegError(converted);
                audioEnabled_ = false;
                return false;
            }
            if (converted > 0) {
                const std::size_t written = audioRing_.write(
                    audioPcm_.data(), static_cast<std::size_t>(converted));
                if (written < static_cast<std::size_t>(converted)) {
                    audioStatus_ = "BINK_AUDIO_RING_BUFFER_OVERRUN";
                }
            }
        }
    }

    void decodeAudioPacket(const AVPacket* packet) noexcept {
        if (!audioEnabled_ || !audioCodec_ || !packet) return;
        int result = avcodec_send_packet(audioCodec_, packet);
        if (result == AVERROR(EAGAIN)) {
            if (!drainAudioFrames()) return;
            result = avcodec_send_packet(audioCodec_, packet);
        }
        if (result < 0) {
            audioStatus_ = "BINK_AUDIO_PACKET_SUBMIT_FAILED: " + ffmpegError(result);
            audioEnabled_ = false;
            return;
        }
        drainAudioFrames();
    }

    void flushAudioDecoder() noexcept {
        if (!audioEnabled_ || audioFlushSent_ || !audioCodec_) return;
        audioFlushSent_ = true;
        int result = avcodec_send_packet(audioCodec_, nullptr);
        if (result == AVERROR(EAGAIN)) {
            drainAudioFrames();
            result = avcodec_send_packet(audioCodec_, nullptr);
        }
        if (result >= 0 || result == AVERROR_EOF) {
            drainAudioFrames();
        } else {
            audioStatus_ = "BINK_AUDIO_FLUSH_FAILED: " + ffmpegError(result);
        }
    }

    bool decodeNextFrame() noexcept {
        if (!decoderReady_ || finished_) return false;
        for (;;) {
            int result = avcodec_receive_frame(codec_, frame_);
            if (result == 0) {
                sws_ = sws_getCachedContext(
                    sws_, frame_->width, frame_->height,
                    static_cast<AVPixelFormat>(frame_->format),
                    width_, height_, AV_PIX_FMT_RGBA,
                    SWS_BILINEAR, nullptr, nullptr, nullptr);
                if (!sws_) {
                    status_ = "BINK_SWS_CONTEXT_FAILED";
                    finished_ = true;
                    return false;
                }
                const auto required = static_cast<std::size_t>(width_)
                    * static_cast<std::size_t>(height_) * 4U;
                try {
                    rgba_.resize(required);
                } catch (...) {
                    status_ = "BINK_RGBA_BUFFER_ALLOCATION_FAILED";
                    finished_ = true;
                    av_frame_unref(frame_);
                    return false;
                }
                std::uint8_t* destination[] = {rgba_.data(), nullptr, nullptr, nullptr};
                int linesize[] = {width_ * 4, 0, 0, 0};
                const int rows = sws_scale(sws_, frame_->data, frame_->linesize,
                                           0, frame_->height, destination, linesize);
                av_frame_unref(frame_);
                if (rows != height_) {
                    status_ = "BINK_FRAME_CONVERSION_FAILED";
                    finished_ = true;
                    return false;
                }
                ++decodedFrames_;
                status_ = "BINK1_PLAYING | frame "
                    + std::to_string(decodedFrames_)
                    + (frameCount_ ? "/" + std::to_string(frameCount_) : "")
                    + (audioEnabled_ ? " | audio=ON" : " | audio=OFF");
                return true;
            }
            if (result == AVERROR_EOF) {
                finished_ = true;
                status_ = "BINK1_VIDEO_FINISHED | audio not connected";
                return false;
            }
            if (result != AVERROR(EAGAIN)) {
                status_ = "BINK_DECODE_FAILED: " + ffmpegError(result);
                finished_ = true;
                return false;
            }

            if (demuxEof_) {
                flushAudioDecoder();
                if (!flushSent_) {
                    result = avcodec_send_packet(codec_, nullptr);
                    flushSent_ = true;
                    if (result < 0 && result != AVERROR_EOF) {
                        status_ = "BINK_DECODER_FLUSH_FAILED: " + ffmpegError(result);
                        finished_ = true;
                        return false;
                    }
                    continue;
                }
                finished_ = true;
                status_ = "BINK1_VIDEO_FINISHED | audio not connected";
                return false;
            }

            bool packetSent = false;
            while ((result = av_read_frame(format_, packet_)) >= 0) {
                if (audioEnabled_ && packet_->stream_index == audioStreamIndex_) {
                    decodeAudioPacket(packet_);
                    av_packet_unref(packet_);
                    continue;
                }
                if (packet_->stream_index == videoStream_) {
                    result = avcodec_send_packet(codec_, packet_);
                    av_packet_unref(packet_);
                    if (result < 0 && result != AVERROR(EAGAIN)) {
                        status_ = "BINK_PACKET_SUBMIT_FAILED: " + ffmpegError(result);
                        finished_ = true;
                        return false;
                    }
                    packetSent = true;
                    break;
                }
                av_packet_unref(packet_);
            }
            if (!packetSent) {
                demuxEof_ = true;
            }
        }
    }

    void uploadFrame() noexcept {
        if (rgba_.empty() || !texture_) return;
        glBindTexture(GL_TEXTURE_2D, texture_);
        if (!uploaded_) {
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, width_, height_, 0,
                         GL_RGBA, GL_UNSIGNED_BYTE, rgba_.data());
            uploaded_ = true;
        } else {
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width_, height_,
                            GL_RGBA, GL_UNSIGNED_BYTE, rgba_.data());
        }
        glBindTexture(GL_TEXTURE_2D, 0);
    }

    void updateViewport() noexcept {
        if (screenWidth_ <= 0 || screenHeight_ <= 0 || width_ <= 0 || height_ <= 0) {
            return;
        }
        const float screenAspect = static_cast<float>(screenWidth_)
                                / static_cast<float>(screenHeight_);
        const float videoAspect = static_cast<float>(width_)
                                / static_cast<float>(height_);
        int viewportWidth = screenWidth_;
        int viewportHeight = screenHeight_;
        if (screenAspect > videoAspect) {
            viewportWidth = static_cast<int>(
                static_cast<float>(screenHeight_) * videoAspect);
        } else {
            viewportHeight = static_cast<int>(
                static_cast<float>(screenWidth_) / videoAspect);
        }
        const int x = (screenWidth_ - viewportWidth) / 2;
        const int y = (screenHeight_ - viewportHeight) / 2;
        glViewport(x, y, viewportWidth, viewportHeight);
    }

    void closeDecoder() noexcept {
        decoderReady_ = false;
        if (audioStream_) {
            if (audioStarted_) AAudioStream_requestStop(audioStream_);
            AAudioStream_close(audioStream_);
            audioStream_ = nullptr;
        }
        audioStarted_ = false;
        audioEnabled_ = false;
        if (audioFrame_) av_frame_free(&audioFrame_);
        if (audioCodec_) avcodec_free_context(&audioCodec_);
        if (audioResampler_) swr_free(&audioResampler_);
        if (sws_) sws_freeContext(sws_);
        sws_ = nullptr;
        if (packet_) av_packet_free(&packet_);
        if (frame_) av_frame_free(&frame_);
        if (codec_) avcodec_free_context(&codec_);
        if (format_) avformat_close_input(&format_);
        if (io_) avio_context_free(&io_);
        format_ = nullptr;
        io_ = nullptr;
    }

    SourceReader reader_;
    AVIOContext* io_ = nullptr;
    AVFormatContext* format_ = nullptr;
    AVCodecContext* codec_ = nullptr;
    AVFrame* frame_ = nullptr;
    AVPacket* packet_ = nullptr;
    AVCodecContext* audioCodec_ = nullptr;
    AVFrame* audioFrame_ = nullptr;
    SwrContext* audioResampler_ = nullptr;
    AAudioStream* audioStream_ = nullptr;
    AudioRingBuffer audioRing_;
    std::vector<float> audioPcm_;
    SwsContext* sws_ = nullptr;
    int videoStream_ = -1;
    int audioStreamIndex_ = -1;
    int width_ = 0;
    int height_ = 0;
    int screenWidth_ = 0;
    int screenHeight_ = 0;
    std::uint64_t frameCount_ = 0;
    std::uint64_t decodedFrames_ = 0;
    double frameDuration_ = 1.0 / 30.0;
    double accumulator_ = 0.0;
    bool decoderReady_ = false;
    bool audioEnabled_ = false;
    bool audioStarted_ = false;
    bool audioFlushSent_ = false;
    bool demuxEof_ = false;
    bool flushSent_ = false;
    bool finished_ = false;
    bool uploaded_ = false;
    std::vector<std::uint8_t> rgba_;
    GLuint program_ = 0;
    GLuint texture_ = 0;
    GLuint vao_ = 0;
    GLint samplerLocation_ = -1;
    std::string status_ = "BINK_NOT_INITIALIZED";
    std::string audioStatus_ = "BINK_AUDIO_NOT_INITIALIZED";
    std::string graphicsError_;
};

} // namespace

std::unique_ptr<Engine> createBinkVideoEngine(
    const assets::GameData& data,
    const std::function<void(const char*)>& progress) {
    auto source = data.files().open(kMoviePath);
    if (!source) {
        if (progress) progress("BINK_INTRO_NOT_IMPORTED");
        return nullptr;
    }

    auto engine = std::make_unique<BinkVideoEngine>(std::move(source));
    std::string error;
    if (!engine->openDecoder(error)) {
        if (progress) {
            const std::string message = "BINK_OPEN_REJECTED: " + error;
            progress(message.c_str());
        }
        return nullptr;
    }
    if (progress) progress("BINK1_VIDEO_DECODER_OPENED");
    return engine;
}

} // namespace tod
