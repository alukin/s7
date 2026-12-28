// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later

#ifndef S7CORE_INCLUDE_S7_FILTER_DESIGN_HPP
#define S7CORE_INCLUDE_S7_FILTER_DESIGN_HPP

// Digital filters designed from analog parameters (docs/FILTER_DESIGN_ELEMENTS.md).
//
// Biquad: one second-order section from the RBJ audio-EQ cookbook, or a
// first-order low-pass, high-pass or allpass section (lowpass1, highpass1,
// allpass1), all by the bilinear transform prewarped at the frequency.
// AnalogPrototypeFilter: Butterworth, Chebyshev I or Bessel prototypes of
// order 1-12, transformed to low-pass, high-pass, band-pass or band-stop at
// prewarped edges and mapped by the bilinear transform.
//
// Both run as a cascade of second-order sections (z^-1 state only, transposed
// direct form II). Their parameters are physical frequencies, so they are
// rate-following elements (doc/S7_Sample_Rate_Model.md section 8.2): they
// declare no rate and compute their coefficients for the rate they adopt.

#include "s7/element.hpp"
#include "s7/rate.hpp"
#include "s7/signal_types.hpp"

#include <complex>
#include <functional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace s7 {
namespace filter_design {

// H(z) = (b0 + b1 z^-1 + b2 z^-2) / (1 + a1 z^-1 + a2 z^-2). A first-order
// section has b2 = a2 = 0.
template <typename Real>
struct SectionT {
    Real b0{1}, b1{}, b2{}, a1{}, a2{};
};
using Section = SectionT<long double>;

enum class BiquadKind { Lowpass, Highpass, Bandpass, Notch, Allpass, Peak, Lowshelf, Highshelf, Lowpass1, Highpass1, Allpass1 };
enum class Response { Butterworth, Chebyshev1, Bessel };
enum class Band { Lowpass, Highpass, Bandpass, Bandstop };

// The parameter names used in documents; each throws std::invalid_argument
// listing the accepted names.
[[nodiscard]] BiquadKind biquad_kind(std::string_view name);
[[nodiscard]] Response response(std::string_view name);
[[nodiscard]] Band band(std::string_view name);

template <typename Real>
struct BiquadSpecT {
    BiquadKind kind{BiquadKind::Lowpass};
    Real frequency_hz{1000};
    Real q{math::sqrt(Real{0.5})};
    Real gain_db{0};  // peak and shelves
};
using BiquadSpec = BiquadSpecT<double>;
using BiquadSpec128 = BiquadSpecT<float128_t>;

inline constexpr int kMaxPrototypeOrder = 12;

template <typename Real>
struct PrototypeSpecT {
    Response response{Response::Butterworth};
    Band band{Band::Lowpass};
    int order{2};             // prototype order; band filters have twice as many poles
    Real cutoff_hz{100};     // low-pass and high-pass
    Real low_hz{50};         // band-pass and band-stop
    Real high_hz{200};
    Real ripple_db{1};       // Chebyshev I passband ripple
};
using PrototypeSpec = PrototypeSpecT<double>;
using PrototypeSpec128 = PrototypeSpecT<float128_t>;

// Rate-independent checks (positive, finite, ordered, order 1-12).
// Throw std::invalid_argument naming the parameter.
void validate(const BiquadSpec& spec);
void validate(const BiquadSpec128& spec);
void validate(const PrototypeSpec& spec);
void validate(const PrototypeSpec128& spec);

// The normal design uses long double for intermediate accuracy. The
// binary128 design keeps the parameters, intermediate values and sections in F128.
template <typename Real>
using DesignReal = std::conditional_t<std::is_same_v<Real, float128_t>, float128_t, long double>;

// The cascade for `rate`. Throws std::invalid_argument when a frequency is
// not below half the rate.
[[nodiscard]] std::vector<Section> design(const BiquadSpec& spec, const Rate& rate);
[[nodiscard]] std::vector<SectionT<float128_t>> design(const BiquadSpec128& spec, const Rate& rate);
[[nodiscard]] std::vector<Section> design(const PrototypeSpec& spec, const Rate& rate);
[[nodiscard]] std::vector<SectionT<float128_t>> design(const PrototypeSpec128& spec, const Rate& rate);

// The cascade's frequency response at `frequency_hz` for `rate`.
[[nodiscard]] std::complex<long double> response_at(std::span<const Section> sections, long double frequency_hz,
                                                    const Rate& rate);

} // namespace filter_design

// The element both filter types share: a cascade of second-order sections
// whose coefficients `design` computes for the adopted rate. Real and complex
// floating types; coefficients are real, in the signal's component type.
// Zero initial state; the current input feeds through.
template <SignalType Type>
class SectionFilterT final : public Element {
public:
    using value_type = signal_storage_t<Type>;
    using coefficient_type = signal_storage_t<component_signal_type(Type)>;
    using DesignReal = filter_design::DesignReal<coefficient_type>;
    using Section = filter_design::SectionT<DesignReal>;
    using Designer = std::function<std::vector<Section>(const Rate&)>;

    // type_name must outlive the element (a string literal).
    SectionFilterT(std::string_view type_name, Designer design)
        : Element(type_name, true), design_(std::move(design))
    {
        register_input(0, port_names::in, Type, nullptr);
        register_output(0, port_names::out, Type, &output_value_);
    }

    void adopt_rate(const Rate& rate) override
    {
        auto designed = design_(rate);
        std::vector<Stage> sections;
        sections.reserve(designed.size());
        for (const auto& s : designed) {
            Stage stage{static_cast<coefficient_type>(s.b0), static_cast<coefficient_type>(s.b1),
                        static_cast<coefficient_type>(s.b2), static_cast<coefficient_type>(s.a1),
                        static_cast<coefficient_type>(s.a2)};
            // Rounding to a narrow type can move a pole onto or outside the
            // unit circle (very low or very narrow filters in F32): refuse
            // rather than run an unstable filter. Stability triangle of
            // 1 + a1 z^-1 + a2 z^-2.
            const auto a1 = static_cast<DesignReal>(stage.a1), a2 = static_cast<DesignReal>(stage.a2);
            if (!(a2 < 1 && a2 > -1 && a1 < 1 + a2 && a1 > -1 - a2)) {
                throw std::invalid_argument(std::string(type_name()) + " is unstable once its coefficients are rounded to " +
                                            std::string(signal_type_name(component_signal_type(Type))) +
                                            "; use a wider type or a less extreme frequency.");
            }
            sections.push_back(stage);
        }
        designed_ = std::move(designed);
        sections_ = std::move(sections);
        output_value_ = value_type{};
    }

    void step() override
    {
        if (sections_.empty()) {
            throw std::logic_error(std::string(type_name()) + " follows its domain's rate and has not adopted one.");
        }
        value_type x = read_input<value_type>(0);
        for (auto& s : sections_) {
            const value_type y = s.b0 * x + s.s1;
            s.s1 = s.b1 * x - s.a1 * y + s.s2;
            s.s2 = s.b2 * x - s.a2 * y;
            x = y;
        }
        output_value_ = x;
    }

    // The sections designed for the adopted rate, before rounding.
    [[nodiscard]] std::span<const Section> designed_sections() const { return designed_; }

private:
    struct Stage {
        coefficient_type b0, b1, b2, a1, a2;
        value_type s1{}, s2{};
    };
    Designer design_;
    std::vector<Section> designed_;
    std::vector<Stage> sections_;
    value_type output_value_{};
};

} // namespace s7

#endif // S7CORE_INCLUDE_S7_FILTER_DESIGN_HPP
