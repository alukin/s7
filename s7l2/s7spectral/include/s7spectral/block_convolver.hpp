// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: MIT-0
#pragma once

#include "s7spectral/analysis.hpp"
#include <s7/element.hpp>

namespace s7spectral {

// Overlap-save FIR with scalar input and output. A block of B valid samples
// becomes available on its last input tick, giving B-1 ticks of output delay.
class FFTBlockConvolver final : public s7::Element {
public:
    FFTBlockConvolver(std::size_t fft_size, std::size_t block_size, std::span<const double> taps)
        : Element("FFTBlockConvolver", true), transform_(fft_size)
    {
        if (block_size == 0 || block_size > fft_size || taps.empty() || taps.size()-1 > fft_size-block_size)
            throw std::invalid_argument("FFTBlockConvolver requires fft_size >= block_size + tap_count - 1");
        response_.resize(fft_size);
        for (std::size_t i = 0; i < taps.size(); ++i) {
            if (!std::isfinite(taps[i])) throw std::invalid_argument("FFTBlockConvolver requires finite taps");
            response_[i] = taps[i];
        }
        transform_.apply(response_);
        history_.resize(fft_size);
        work_.resize(fft_size);
        block_.resize(block_size);
        previous_block_.resize(block_size);
        register_input(0, "in", s7::SignalType::F64, nullptr);
        register_output(0, "out", s7::SignalType::F64, &output_);
        register_output(1, "block_ready", s7::SignalType::F64, &ready_);
    }

    void step() override {
        replaced_ = history_[next_];
        history_[next_] = read_input<double>(0);
        if (++next_ == history_.size()) next_ = 0;
        ready_ = 0;
        if (++position_ == block_.size()) {
            // next_ points to the oldest sample. The prefix includes the
            // previous block's history, so discard all but the last B bins in time.
            const auto mid = std::copy(history_.begin()+next_, history_.end(), work_.begin());
            std::copy(history_.begin(), history_.begin()+next_, mid);
            transform_.apply(work_);
            for (std::size_t k = 0; k < work_.size(); ++k) work_[k] *= response_[k];
            transform_.apply(work_, true);
            previous_block_.swap(block_);
            const auto start = work_.size()-block_.size();
            for (std::size_t k = 0; k < block_.size(); ++k) block_[k] = work_[start+k].real();
            position_ = 0;
            ready_ = 1;
        }
        output_ = block_[position_];
    }

    void on_step_repeats() noexcept override {
        if (position_ == 0) {
            previous_block_.swap(block_);
            position_ = block_.size();
        }
        --position_;
        next_ = next_ == 0 ? history_.size()-1 : next_-1;
        history_[next_] = replaced_;
    }

private:
    Transform transform_;
    std::vector<Complex> response_, work_;
    std::vector<double> history_, block_, previous_block_;
    std::size_t next_{}, position_{};
    double replaced_{}, output_{}, ready_{};
};

} // namespace s7spectral
