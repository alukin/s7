// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later

#include "s7/io.hpp"
#include "s7/metadata_json.hpp"
#include "io_metadata.hpp"
#include "wav_elements.hpp"

#include <utility>

namespace s7 {

void register_io_elements(ElementRegistry& registry) {
    static const ElementMetadataLibrary metadata(resources::io_metadata);
    io::register_wav_elements(registry, metadata);
    for (const std::string name : {"RecordedSource", "RecordingSink"}) {
        if (registry.find(name)) continue;
        const bool sink=name=="RecordingSink";
        registry.register_element(ElementDescriptor(name,[sink](const ElementCreationContext& ctx) -> std::unique_ptr<Element> {
            const auto encoding = ctx.get_string("format");
            const auto format = encoding == "csv" ? io::RecordingFormat::Csv
                : encoding == "gnuplot-text" ? io::RecordingFormat::Gnuplot : io::RecordingFormat::CompactBinary;
            const auto path=ctx.get_string("file_path");
            const auto rate=ctx.get_real("sample_rate_hz");
            return visit_signal_type(ctx.type(), [&]<SignalType Type>() -> std::unique_ptr<Element> {
                if constexpr (Type == SignalType::F64 || Type == SignalType::C64 ||
                              Type == SignalType::F128 || Type == SignalType::C128) {
                    using T = signal_storage_t<Type>;
                    if (sink)
                        return std::make_unique<io::RecordingSink<T>>(path, rate, format, ctx.get_string("description"));
                    const auto behavior = ctx.get_string("end_behavior");
                    const auto end = behavior == "hold" ? io::ReplayEnd::Hold
                                   : behavior == "repeat" ? io::ReplayEnd::Repeat : io::ReplayEnd::Error;
                    return std::make_unique<io::RecordedSource<T>>(path, rate, format, end);
                } else {
                    throw std::invalid_argument("Unsupported recording signal type.");
                }
            });
        },metadata.at(name)));
    }
}

void IoCatalog::register_input(IoChannel channel) {
    inputs_.push_back(std::move(channel));
}

void IoCatalog::register_output(IoChannel channel) {
    outputs_.push_back(std::move(channel));
}

const std::vector<IoChannel>& IoCatalog::inputs() const {
    return inputs_;
}

const std::vector<IoChannel>& IoCatalog::outputs() const {
    return outputs_;
}

} // namespace s7

