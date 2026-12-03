// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later
#include "radio.hpp"
#include <s7/element_registry.hpp>
#include <cstdint>

namespace s7::radio {
namespace {
class ModeSFrameDecoder final : public Element {
public:
    ModeSFrameDecoder() : Element("ModeSFrameDecoder", true) {
        register_input(0, "pulse", SignalType::F64, nullptr);
        register_input(1, "valid", SignalType::I16, nullptr);
        register_output(0, "event", SignalType::I16, &event_);
        register_output(1, "octet", SignalType::I16, &octet_);
    }

    std::optional<Rate> declared_rate() const override { return Rate{2000000, 1}; }

    void step() override {
        event_ = 0;
        octet_ = -1;
        if (!read_input<std::int16_t>(1)) {
            if (receiving_) event_ = -4;
            receiving_ = false;
            window_ = 0;
            return;
        }
        const double decision = read_input<double>(0);
        if (decision != 0 && decision != 1)
            throw std::domain_error("ModeSFrameDecoder requires binary pulse decisions");
        const bool pulse = decision == 1;
        window_ = static_cast<std::uint16_t>((window_ << 1) | pulse);
        if (!receiving_) {
            // At one sample per half-microsecond, highs occupy slots 0, 2, 7, 9.
            if (window_ == 0xa140) {
                receiving_ = true;
                first_half_ = true;
                bits_ = 0;
                byte_ = 0;
                remainder_ = 0;
                event_ = 1;
            }
            return;
        }
        if (first_half_) {
            first_ = pulse;
            first_half_ = false;
            return;
        }
        first_half_ = true;
        if (first_ == pulse) {
            event_ = -1;
            receiving_ = false;
            return;
        }
        byte_ = static_cast<std::uint8_t>((byte_ << 1) | first_);
        const auto carry = remainder_ & 0x800000;
        remainder_ = ((remainder_ << 1) | first_) & 0xffffff;
        if (carry) remainder_ ^= 0xfff409;
        ++bits_;
        if (bits_ % 8 == 0) octet_ = byte_;
        if (bits_ == 5) {
            format_ = byte_;
            length_ = format_ >= 16 ? 112 : 56;
        }
        if (bits_ >= 5 && bits_ == length_) {
            if (format_ != 17) event_ = -3;
            else event_ = remainder_ == 0 ? 2 : -2;
            receiving_ = false;
        }
    }

private:
    std::uint16_t window_{};
    std::uint32_t remainder_{};
    std::uint8_t byte_{};
    int bits_{}, length_{}, format_{};
    bool receiving_{}, first_half_{}, first_{};
    std::int16_t event_{}, octet_{-1};
};
}

void register_mode_s_decoder(ElementRegistry& registry) {
    ElementMetadata meta;
    meta.type_name = "ModeSFrameDecoder";
    meta.display_name = "Mode S Frame Decoder";
    meta.description = "Find the Mode S preamble in 2 MHz half-bit decisions, decode PPM octets and "
                       "check direct 24-bit parity for 112-bit DF17 extended squitters.";
    meta.category = "radio";
    meta.library = "s7radio";
    meta.version = "1.0.0";
    meta.input_ports = {{"pulse", "Binary half-bit pulse decision", SignalType::F64},
                        {"valid", "Zero marks a capture discontinuity", SignalType::I16}};
    meta.output_ports = {{"event", "1 preamble, 2 valid DF17, -1 PPM, -2 CRC, -3 other format, -4 gap", SignalType::I16},
                         {"octet", "Tentative frame octet, -1 between octets", SignalType::I16}};
    registry.register_element(ElementDescriptor(meta.type_name, [](const ElementCreationContext&) {
        return std::make_unique<ModeSFrameDecoder>();
    }, meta));
}
}
