// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-S7-plugin-permission

// Diagram editing (offscreen): connection rules, wire trees, deletion,
// undo, routing around elements, user bends and the file round trip.

#include "diagram/connection_planner.hpp"
#include "diagram/diagram_geometry.hpp"
#include "diagram/diagram_routing.hpp"
#include "diagram/diagram_scene.hpp"
#include "diagram/net_model.hpp"
#include "diagram/wire_removal_planner.hpp"
#include "diagram/wire_router.hpp"
#include "element_requirements.hpp"
#include "scene_serializer.hpp"

#include <s7/builtin_element_registry.hpp>
#include <s7/element_registry.hpp>
#include <s7/net.hpp>
#include <s7/plugin_loader.hpp>

#include <qschematic/commands/item_move.hpp>

#include <QApplication>
#include <QGraphicsSceneMouseEvent>
#include <QImage>
#include <QPainter>
#include <QSizeF>
#include <QUndoStack>
#include <QVector2D>

#include <cmath>
#include <iostream>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <string>

using namespace s7studio::diagram;

namespace {

int failures = 0;

void check(const bool condition, const std::string& what)
{
    if (!condition) {
        std::cout << "FAILED: " << what << '\n';
        ++failures;
    }
}

auto element(const std::string& id, const std::string& type, boost::json::object params = {}) -> ElementNode::Element
{
    ElementNode::Element result;
    result.id = id;
    result.type = type;
    result.params = std::move(params);
    return result;
}

auto out(const std::shared_ptr<ElementNode>& node, const int index = 0) -> WireEnd
{
    return WireEnd::onPort(node, PortDirection::Output, index);
}

auto in(const std::shared_ptr<ElementNode>& node, const int index = 0) -> WireEnd
{
    return WireEnd::onPort(node, PortDirection::Input, index);
}

auto connections(const DiagramScene& scene) -> std::set<std::string>
{
    std::set<std::string> result;
    for (const auto& connection : NetModel(scene).connections()) {
        result.insert(connection.from.element + ":" + std::to_string(connection.from.port) + "->" + connection.to.element + ":" +
                      std::to_string(connection.to.port));
    }
    return result;
}

auto wireInto(const DiagramScene& scene, const std::shared_ptr<ElementNode>& node, const int index) -> std::shared_ptr<SignalWire>
{
    for (const auto& wire : scene.signalWires()) {
        if (wire->downstream.sameAs(in(node, index))) {
            return wire;
        }
    }
    return nullptr;
}

// Every route is orthogonal, starts and ends at its anchors, stays out of
// elements, passes its user bends, and branches start on their trunk.
void checkRoutes(const DiagramScene& scene, const std::string& when)
{
    for (const auto& wire : scene.signalWires()) {
        const auto points = wire->pointsAbsolute();
        const std::string name = when + ": wire into " + (wire->downstream.node.lock() ? wire->downstream.node.lock()->id() : "?");
        check(points.size() >= 2, name + " has a route");
        if (points.size() < 2) {
            continue;
        }
        if (const auto port = wire->downstream.port()) {
            check(QLineF(points.back(), port->scenePos()).length() < 0.5, name + " ends at its input");
        }
        if (const auto port = wire->upstream.port()) {
            check(QLineF(points.front(), port->scenePos()).length() < 0.5, name + " starts at its output");
        }
        if (wire->upstream.isJunction()) {
            const auto trunk = wire->upstream.wire.lock()->pointsAbsolute();
            bool on = false;
            for (int index = 0; index + 1 < trunk.size(); ++index) {
                const QLineF segment(trunk[index], trunk[index + 1]);
                on = on || std::abs(QLineF(trunk[index], points.front()).length() + QLineF(points.front(), trunk[index + 1]).length() -
                                    segment.length()) < 0.01;
            }
            check(on, name + " starts on its trunk");
        }
        for (int index = 0; index + 1 < points.size(); ++index) {
            const QPointF a = points[index];
            const QPointF b = points[index + 1];
            check(std::abs(a.x() - b.x()) < 0.5 || std::abs(a.y() - b.y()) < 0.5, name + " is orthogonal");
            for (const auto& node : scene.elementNodes()) {
                const QRectF box = QRectF(node->pos(), node->size()).adjusted(2, 2, -2, -2);
                bool crosses = false;
                for (int step = 0; step <= 40; ++step) {
                    crosses = crosses || box.contains(QLineF(a, b).pointAt(step / 40.0));
                }
                check(!crosses, name + " does not cross " + node->id());
            }
        }
        for (const auto& bend : wire->userBends) {
            bool on = false;
            for (int index = 0; index + 1 < points.size(); ++index) {
                on = on || std::abs(QLineF(points[index], bend).length() + QLineF(bend, points[index + 1]).length() -
                                    QLineF(points[index], points[index + 1]).length()) < 0.01;
            }
            check(on, name + " passes its bend");
        }
    }
}

void mouse(DiagramScene& scene, const QEvent::Type type, const QPointF pos, const Qt::MouseButton button = Qt::LeftButton,
           const Qt::KeyboardModifiers modifiers = Qt::NoModifier)
{
    QGraphicsSceneMouseEvent event(type);
    event.setScenePos(pos);
    event.setLastScenePos(pos);
    event.setButtonDownScenePos(button, pos);
    event.setButton(type == QEvent::GraphicsSceneMouseMove ? Qt::NoButton : button);
    event.setButtons(type == QEvent::GraphicsSceneMouseRelease ? Qt::NoButton : Qt::MouseButtons(button));
    event.setModifiers(modifiers);
    QCoreApplication::sendEvent(&scene, &event);
}

void click(DiagramScene& scene, const QPointF pos)
{
    mouse(scene, QEvent::GraphicsSceneMousePress, pos);
    mouse(scene, QEvent::GraphicsSceneMouseRelease, pos);
}

void drag(DiagramScene& scene, const QPointF from, const QPointF to)
{
    mouse(scene, QEvent::GraphicsSceneMousePress, from);
    mouse(scene, QEvent::GraphicsSceneMouseMove, (from + to) / 2.0);
    mouse(scene, QEvent::GraphicsSceneMouseMove, to);
    mouse(scene, QEvent::GraphicsSceneMouseRelease, to);
}

auto reload(const DiagramScene& scene, DiagramScene& into) -> DiagramDocument
{
    SerializationOptions options;
    options.schemaName = QStringLiteral("test");
    const auto saved = SceneSerializer{}.serialize(scene, options);
    SceneSerializer{}.deserialize(DiagramDocument::fromJson(saved.toJson()), into);
    return saved;
}

} // namespace

int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    auto& registry = s7::ElementRegistry::instance();
    s7::register_builtin_elements(registry);
    s7::register_net_elements(registry);

    // Diagram notes are presentation metadata and must round-trip without loss.
    {
        auto document = DiagramDocument::fromJson(boost::json::object{});
        check(document.description.isEmpty(), "missing diagram description means empty text");
        document.description = QString::fromUtf8("Oscillator notes\nОпис моделі — α");
        const auto restored = DiagramDocument::fromJson(document.toJson());
        check(restored.description == document.description, "multiline Unicode description survives serialization");
        bool rejected = false;
        try { static_cast<void>(DiagramDocument::fromJson(boost::json::object{{"description", 42}})); }
        catch (const std::invalid_argument&) { rejected = true; }
        check(rejected, "non-string diagram description is rejected");
    }
    {
        DiagramScene textScene;
        auto frame = textScene.addTextFrame("notes", {{"text", "Original"}}, {40,40});
        const auto before = frame->params();
        auto after = before; after["font_size"] = 18; after["text"] = "Updated";
        textScene.changeTextFrame(frame, after);
        check(frame->params() == after, "text and formatting applied together");
        textScene.undoStack()->undo();
        check(frame->params() == before, "text and formatting undo together");
        textScene.undoStack()->redo();
        DiagramScene reopened;
        reload(textScene, reopened);
        check(reopened.textFrames().front()->params() == after, "text formatting survives redo and file round trip");
        const auto hasLink = [](const TextFrameNode& note, const QUrl& expected) {
            for (int y = 8; y < 100; y += 2) for (int x = 10; x < 240; x += 2)
                if (note.linkAt(QPointF(x, y)) == expected) return true;
            return false;
        };
        after["text_format"] = "markdown";
        after["font_size"] = 10;
        after["text"] = "[Read MIT](https://ocw.mit.edu/)";
        textScene.changeTextFrame(frame, after);
        check(hasLink(*frame, QUrl("https://ocw.mit.edu/")), "Markdown link hit region uses rendered label");
        check(frame->linkAt(QPointF(2, 2)).isEmpty(), "frame border is not a link");
        reload(textScene, reopened);
        check(hasLink(*reopened.textFrames().front(), QUrl("https://ocw.mit.edu/")), "Markdown link survives save/load");
        after["text_format"] = "plain";
        after["text"] = "Read https://ocw.mit.edu/, then compare x[n-1].";
        textScene.changeTextFrame(frame, after);
        check(hasLink(*frame, QUrl("https://ocw.mit.edu/")), "plain URL is clickable without adjacent punctuation");
    }
    {
        DiagramScene edits;
        const auto node = edits.addElement(element("changing", "Gain"), {40, 40});
        check(node->gridSize() == QSize(9, 5), "one-input element starts at its minimum height");
        auto adder = node->element();
        adder.type = "Adder";
        adder.params = {{"weights", boost::json::array{1, 1, 1, 1}}};
        edits.changeElement(node, adder);
        check(node->inputs().size() == 4 && node->gridSize() == QSize(9, 9),
              "adding ports expands the element to fit them");
        edits.undoStack()->undo();
        check(node->element().type == "Gain" && node->inputs().size() == 1 && node->gridSize() == QSize(9, 5),
              "undoing a port-count edit restores the prior dimensions");
        edits.undoStack()->redo();
        check(node->element().type == "Adder" && node->inputs().size() == 4 && node->gridSize() == QSize(9, 9),
              "redoing a port-count edit restores the expanded dimensions");
    }
    {
        DiagramScene sizes;
        const auto source = sizes.addElement(element("source", "Constant"), {40, 40});
        const auto sink = sizes.addElement(element("sink", "Gain"), {400, 40});
        check(sizes.connectEnds(out(source), in(sink)).isEmpty(), "resize fixture connects");
        const auto originalSchema = NetModel(sizes).schemaJson("resize");
        const int edits = sizes.undoStack()->count();
        sink->setSelected(true);
        const auto handle = sink->resizeHandleSceneRect().center();
        drag(sizes, handle, handle + QPointF(3 * kGridStep, 2 * kGridStep));
        check(sink->gridSize() == QSize(12, 7) && sizes.undoStack()->count() == edits + 1,
              "corner drag snaps dimensions and produces one undo edit");
        checkRoutes(sizes, "after resize");
        check(NetModel(sizes).schemaJson("resize") == originalSchema, "resizing does not change the runtime graph");
        sizes.undoStack()->undo();
        check(sink->gridSize() == QSize(9, 5), "resize undo restores dimensions");
        checkRoutes(sizes, "after resize undo");
        sizes.undoStack()->redo();
        check(sink->gridSize() == QSize(12, 7), "resize redo restores dimensions");
        DiagramScene reopened;
        const auto saved = reload(sizes, reopened);
        check(saved.diagram.at("nodes").as_array().size() == 2 && reopened.elementNode("sink")->gridSize() == QSize(12, 7),
              "resized geometry survives file round trip");
        checkRoutes(reopened, "after resized file round trip");

        const auto cancelHandle = sink->resizeHandleSceneRect().center();
        mouse(sizes, QEvent::GraphicsSceneMousePress, cancelHandle);
        mouse(sizes, QEvent::GraphicsSceneMouseMove, cancelHandle + QPointF(60, 40));
        sizes.handleKey(Qt::Key_Escape, Qt::NoModifier);
        mouse(sizes, QEvent::GraphicsSceneMouseRelease, cancelHandle + QPointF(60, 40));
        check(sink->gridSize() == QSize(12, 7) && sizes.undoStack()->count() == edits + 1,
              "Escape cancels resize without a new edit");
        sizes.clearSelection();
        sink->setSelected(true);
        check(sizes.copySelection() && sizes.pasteSelection({800, 300}) &&
              sizes.elementNode("sink_copy1") && sizes.elementNode("sink_copy1")->gridSize() == QSize(12, 7),
              "copy and paste preserve custom element dimensions");
        // Port-count changes keep two-step spacing on elements of default
        // height and grow resized-down ones only as far as their ports need.
        static_assert(elementRowsForPorts(5, 3) == 7 && elementRowsForPorts(9, 2) == 9);
        static_assert(elementRowsForPorts(2, 2) == 3 && elementRowsForPorts(4, 2) == 4);
        sizes.resizeElement(sink, QSize(1, 1));
        check(sink->gridSize() == QSize(2, 2), "a one-input, one-output element shrinks to two by two steps");
        check(QVector2D(sink->inputs().front()->scenePos() - (sink->pos() + QPointF(0, kGridStep))).length() < 1e-3 &&
              QVector2D(sink->outputs().front()->scenePos() - (sink->pos() + QPointF(2 * kGridStep, kGridStep))).length() < 1e-3,
              "ports of a minimum element stay on the grid");
        checkRoutes(sizes, "after minimum resize");
        {
            // Small elements still paint their text, scaled and clipped.
            QImage image(60, 60, QImage::Format_ARGB32_Premultiplied); image.fill(Qt::white);
            QPainter painter(&image); sink->paint(&painter, nullptr, nullptr); painter.end();
            bool drawn = false;
            for (int y = 0; y < image.height() && !drawn; ++y)
                for (int x = 0; x < image.width() && !drawn; ++x) drawn = image.pixel(x, y) != qRgb(255, 255, 255);
            check(drawn, "a minimum element paints");
        }
        const auto adder = sizes.addElement(element("narrow_adder", "Adder"), {400, 400});
        sizes.resizeElement(adder, QSize(1, 1));
        check(adder->gridSize() == QSize(2, 3), "a two-input element keeps a row per port and one below");
        check(std::abs(adder->inputs()[0]->scenePos().y() - (adder->pos().y() + kGridStep)) < 1e-3 &&
              std::abs(adder->inputs()[1]->scenePos().y() - (adder->pos().y() + 2 * kGridStep)) < 1e-3,
              "ports of a short element are one step apart");
        DiagramScene smallReopened;
        static_cast<void>(reload(sizes, smallReopened));
        check(smallReopened.elementNode("sink")->gridSize() == QSize(2, 2) &&
              smallReopened.elementNode("narrow_adder")->gridSize() == QSize(2, 3), "small dimensions persist");
        for (const auto& size : {boost::json::array{1, 5}, boost::json::array{5, 1}}) {
            auto invalid = saved;
            invalid.diagram.at("nodes").as_array()[1].as_object()["size"] = size;
            bool rejected = false;
            try { DiagramScene bad; SceneSerializer{}.deserialize(invalid, bad); }
            catch (const std::runtime_error&) { rejected = true; }
            check(rejected, "reopening refuses element dimensions below the usable minimum");
        }
    }
    {
        DiagramScene obstacles;
        const auto source = obstacles.addElement(element("source", "Constant"), {40, 100});
        const auto sink = obstacles.addElement(element("sink", "Gain"), {700, 100});
        const auto blocker = obstacles.addElement(element("blocker", "Constant"), {340, 20});
        check(obstacles.connectEnds(out(source), in(sink)).isEmpty(), "disconnected obstacle fixture connects");
        check(obstacles.signalWires().size() == 1 &&
              obstacles.signalWires().front()->upstream.node.lock() == source &&
              obstacles.signalWires().front()->downstream.node.lock() == sink,
              "resized obstacle has no incident wires");
        checkRoutes(obstacles, "before disconnected obstacle resize");
        const auto originalRoute = obstacles.signalWires().front()->pointsAbsolute();
        blocker->setSelected(true);
        const auto handle = blocker->resizeHandleSceneRect().center();
        mouse(obstacles, QEvent::GraphicsSceneMousePress, handle);
        mouse(obstacles, QEvent::GraphicsSceneMouseMove, handle + QPointF(0, 3 * kGridStep));
        check(obstacles.signalWires().front()->pointsAbsolute() != originalRoute,
              "disconnected obstacle reroutes the unrelated wire during preview");
        checkRoutes(obstacles, "during disconnected obstacle resize");
        mouse(obstacles, QEvent::GraphicsSceneMouseRelease, handle + QPointF(0, 3 * kGridStep));
        check(blocker->gridSize() == QSize(9, 8), "disconnected obstacle resize is committed");
        checkRoutes(obstacles, "after disconnected obstacle resize");
        obstacles.undoStack()->undo();
        checkRoutes(obstacles, "after disconnected obstacle resize undo");
        obstacles.undoStack()->redo();
        checkRoutes(obstacles, "after disconnected obstacle resize redo");
    }
    {
        auto nested = element("nested", "MyLibraryElement");
        DiagramScene inner;
        const auto innerNode = inner.addElement(element("inner_source", "Constant"), {40, 40});
        inner.resizeElement(innerNode, QSize(13, 8));
        SerializationOptions options;
        options.schemaName = QStringLiteral("inner");
        const auto innerDocument = SceneSerializer{}.serialize(inner, options);
        nested.schema = innerDocument.runtimeSchema;
        nested.schema.as_object()["diagram"] = innerDocument.diagram;
        DiagramScene root;
        const auto node = root.addElement(nested, {40, 40});
        root.resizeElement(node, QSize(14, 9));
        DiagramScene reopened;
        reload(root, reopened);
        check(reopened.elementNode("nested")->gridSize() == QSize(14, 9),
              "schema-backed element retains its geometry on reopen");
        DiagramScene reopenedInner;
        SceneSerializer{}.deserialize(DiagramDocument::fromJson(reopened.elementNode("nested")->element().schema), reopenedInner);
        check(reopenedInner.elementNode("inner_source")->gridSize() == QSize(13, 8),
              "resized elements inside a nested schema survive root reopen");
        const auto render = [](ElementNode& item) {
            QImage image(180, 100, QImage::Format_ARGB32_Premultiplied);
            image.fill(Qt::white);
            QPainter painter(&image);
            item.paint(&painter, nullptr);
            return image;
        };
        ElementNode normal(element("plain", "Gain"));
        ElementNode framed(nested);
        const auto plainImage = render(normal);
        const auto framedImage = render(framed);
        ElementNode filter(element("filter", "Delay"));
        const auto filterImage = render(filter);
        ElementNode generic(element("generic", "FirFilter"));
        const auto genericImage = render(generic);
        check(framedImage.pixelColor(5,50) != framedImage.pixelColor(8,50) &&
              genericImage.pixelColor(5,50) == genericImage.pixelColor(8,50),
              "nested schema paints a second frame inside the body");
        check(plainImage.pixelColor(60,50) != filterImage.pixelColor(60,50) &&
              plainImage.pixelColor(60,50) != framedImage.pixelColor(60,50),
              "element families and nested schemas use distinct soft fills");
        check(plainImage.pixelColor(150,20) == QColor(Qt::white) &&
              plainImage.pixelColor(60,50) != QColor(Qt::white),
              "gain is a triangle instead of a rectangular body");
        ElementNode sum(element("sum","Adder",{{"weights",boost::json::array{1,-1}}}));
        const std::vector<QPointF> sumAnchors{sum.inputs()[0]->pos(),sum.inputs()[1]->pos(),sum.outputs()[0]->pos()};
        const auto sumImage=render(sum);
        check(sum.inputs()[0]->pos()==sumAnchors[0] && sum.inputs()[1]->pos()==sumAnchors[1] &&
              sum.outputs()[0]->pos()==sumAnchors[2],"painting mathematical symbols does not move ports");
        check(sumImage.pixelColor(55,20)==QColor(Qt::white) && sumImage.pixelColor(90,20)!=QColor(Qt::white),
              "adder has a circular summing body");
        auto positive=sum.element();positive.params["weights"]=boost::json::array{1,1};
        sum.setElement(positive);
        const auto positiveImage=render(sum);
        check(positiveImage!=sumImage,"summing input signs reflect the actual weights");
        positive.params["weights"]=boost::json::array{1,1.0000001};sum.setElement(positive);
        check(render(sum)!=positiveImage,"a rounded near-unit weight is not presented as an exact plus sign");
        auto scaled=normal.element();scaled.params["factor"]=3.;normal.setElement(scaled);
        check(render(normal)!=plainImage,"gain coefficient is visible inside its triangle");
        scaled.params["factor"]=1.0000001;normal.setElement(scaled);
        check(render(normal)!=plainImage,"a rounded gain is marked approximate instead of displaying exact unity");
        ElementNode product(element("product","Multiply"));
        const auto productImage=render(product);
        auto weightedProduct=product.element();weightedProduct.params["factors"]=boost::json::array{2,-3};
        product.setElement(weightedProduct);
        check(render(product)!=productImage,"product input scale factors are visible");
        ElementNode accumulator(element("acc","Accumulator"));
        check(accumulator.toolTip().contains("y[−1] = initial_value"),
              "accumulator notation identifies the S7 prehistory convention");
        accumulator.setProblem("invalid connection");
        check(accumulator.toolTip()=="invalid connection","validation problems take tooltip priority");
        accumulator.setProblem({});
        check(accumulator.toolTip().contains("y[n−1] + x[n]"),"clearing a problem restores the block equation");
        check(QLineF(sum.inputs()[0]->pos(),QPointF(0,20)).length()<1e-3 &&
              QLineF(sum.inputs()[1]->pos(),QPointF(0,60)).length()<1e-3 &&
              QLineF(sum.outputs()[0]->pos(),QPointF(180,40)).length()<1e-3,
              "mathematical symbols keep existing grid port anchors");
        bool coloredText = false;
        for (int y = 68; y < 98; ++y) {
            for (int x = 12; x < 140; ++x) {
                const auto pixel = plainImage.pixelColor(x, y);
                coloredText = coloredText || (pixel.value() < 170 && pixel.green() > pixel.red() + 5);
            }
        }
        check(coloredText, "symbol captions use a readable family-colored ink");
        const auto footerHasInk = [](const QImage& image) {
            for (int y = 76; y < 92; ++y) {
                for (int x = 12; x < 100; ++x) {
                    if (image.pixelColor(x, y).value() < 170) return true;
                }
            }
            return false;
        };
        check(footerHasInk(plainImage) && footerHasInk(filterImage),
              "primitive symbols retain identifying captions");
        if (const auto path=qEnvironmentVariable("S7_SYMBOL_GALLERY");!path.isEmpty()) {
            plainImage.save(path+QStringLiteral(".gain-default.png"));
            ElementNode gainThree(element("plain", "Gain", {{"factor", 3.}}));
            render(gainThree).save(path+QStringLiteral(".gain-three.png"));
            sumImage.save(path+QStringLiteral(".sum-negative.png"));
            positiveImage.save(path+QStringLiteral(".sum-positive.png"));
            const std::vector<std::pair<std::string,boost::json::object>> symbols{
                {"Gain",{{"factor",.5}}},{"Adder",{{"weights",boost::json::array{1,-1}}}},
                {"Multiply",{{"factors",boost::json::array{2,-3}}}},{"Delay",{}},{"Accumulator",{}},{"EulerIntegrator",{}},
                {"BackwardEulerIntegrator",{}},{"TrapezoidIntegrator",{{"mode","sampled"}}},
                {"TrapezoidIntegrator",{}},{"SymplecticIntegrator",{}}};
            const std::vector<std::string> names{"gain","sum","product","delay","running_sum","forward","backward","sampled","implicit","velocity_first"};
            QImage gallery(660,600,QImage::Format_ARGB32_Premultiplied);gallery.fill(Qt::white);
            QPainter painter(&gallery);
            for(std::size_t i=0;i<symbols.size();++i) {
                ElementNode item(element(names[i],symbols[i].first,symbols[i].second));
                painter.save();painter.translate(20+(i%3)*220,10+(i/3)*150);item.paint(&painter,nullptr);
                for(const auto* ports:{&item.inputs(),&item.outputs()}) for(const auto& port:*ports) {
                    painter.save();painter.translate(port->pos());port->paint(&painter,nullptr);painter.restore();
                }
                painter.restore();
            }
            painter.end();check(gallery.save(path),"save mathematical symbol gallery for visual review");
            QImage compact(600,90,QImage::Format_ARGB32_Premultiplied);compact.fill(Qt::white);
            QPainter smallPainter(&compact);
            const std::vector<std::string> smallTypes{"Gain","Adder","Delay","EulerIntegrator","BackwardEulerIntegrator","TrapezoidIntegrator"};
            for(std::size_t i=0;i<smallTypes.size();++i) {
                ElementNode item(element("b"+std::to_string(i),smallTypes[i]));item.setGridSize(QSize(2,2));
                smallPainter.save();smallPainter.translate(15+i*100,5);item.paint(&smallPainter,nullptr);smallPainter.restore();
            }
            smallPainter.end();check(compact.save(path+QStringLiteral(".compact.png")),"save minimum-size symbol gallery");
        }
    }
    {
        DiagramScene annotations;
        const auto source = annotations.addElement(element("source", "Constant"), {40, 40});
        const auto observer = annotations.addElement(element("observer", "Scope"), {400, 40});
        const DiagramProbe probe{PortRef{"source", 0}, QStringLiteral("signal"), QStringLiteral("V")};
        const boost::json::array panel{boost::json::object{{"element_id", "observer"}, {"type", "Scope"}, {"collapsed", false}}};
        annotations.setProbes({probe});
        annotations.setObserversPanel(panel, false, false);
        const int beforeDelete = annotations.undoStack()->count();
        source->setSelected(true);
        observer->setSelected(true);
        annotations.deleteSelection();
        check(annotations.probes().empty() && annotations.observersPanel().empty() &&
                  annotations.undoStack()->count() == beforeDelete + 1,
              "deleting elements removes their probes and observer previews in one edit");
        annotations.undoStack()->undo();
        check(annotations.probes() == std::vector<DiagramProbe>{probe} && annotations.observersPanel() == panel,
              "undo restores probes and observer previews with their elements");
        auto changed = source->element();
        changed.type = "Scope";
        annotations.changeElement(source, changed);
        check(annotations.probes().empty(), "changing an element to one without outputs removes its probe");
        annotations.undoStack()->undo();
        check(annotations.probes() == std::vector<DiagramProbe>{probe}, "undo restores a probe removed by a port change");
    }
    {
        DiagramScene probes;
        probes.addElement(element("a", "Constant"), {40, 40});
        probes.addElement(element("b", "Constant"), {40, 240});
        probes.addProbe(PortRef{"a", 0}, QStringLiteral("first"));
        probes.addProbe(PortRef{"b", 0}, QStringLiteral("second"));
        const auto before = probes.probes();
        const int edits = probes.undoStack()->count();
        check(!probes.renameProbe(PortRef{"b", 0}, QStringLiteral("first")) && probes.probes() == before &&
                  probes.undoStack()->count() == edits,
              "renaming a probe to another probe's name is refused without an edit");
        check(!probes.renameProbe(PortRef{"b", 0}, QString()) && probes.probes() == before,
              "renaming a probe to an empty name is refused");
        check(probes.renameProbe(PortRef{"b", 0}, QStringLiteral("second")) && probes.undoStack()->count() == edits,
              "renaming a probe to its own name succeeds without an edit");
        check(probes.renameProbe(PortRef{"b", 0}, QStringLiteral("third")) && probes.probes().back().name == "third",
              "renaming a probe to an unused name succeeds");
    }
    {
        DiagramScene planningScene;
        const auto source = planningScene.addElement(element("source", "Constant"), {40, 40});
        const auto scope = planningScene.addElement(element("scope", "Scope"), {400, 40});
        std::optional<bool> typesResolve;
        ConnectionPlanner planner(planningScene.elementNodes(), planningScene.signalWires(),
                                  [&] { return NetModel(planningScene).schemaJson("connection_check"); }, typesResolve);
        const int before = planningScene.undoStack()->count();
        auto planned = planner.plan(in(scope), out(source));
        check(planned.problem.isEmpty() && planned.change.addedWires.size() == 1 && planned.change.elements.size() == 1,
              "connection planner groups wire and dynamic port growth");
        check(planningScene.signalWires().empty() && scope->inputs().size() == 1 && planningScene.undoStack()->count() == before,
              "planning a connection does not mutate the scene");
        planningScene.applyChange(planned.change, QStringLiteral("Connect"));
        check(planningScene.signalWires().size() == 1 && scope->inputs().size() == 2 && planningScene.undoStack()->count() == before + 1,
              "the planned wire and port growth apply as one undo step");
        ConnectionPlanner after(planningScene.elementNodes(), planningScene.signalWires(),
                                [&] { return NetModel(planningScene).schemaJson("connection_check"); }, std::nullopt);
        const auto refused = after.plan(out(source), in(scope, 0));
        check(!refused.problem.isEmpty() && refused.change.empty(), "refused planning leaves no change to apply");
        const auto branch = after.plan(out(source), in(scope, 1));
        check(branch.problem.isEmpty() && branch.change.addedWires.size() == 1 &&
                  branch.change.addedWires.front()->upstream.isJunction() && planningScene.signalWires().size() == 1,
              "fan-out planning branches from the first wire without changing the scene");
        planningScene.undoStack()->undo();
        check(planningScene.signalWires().empty() && scope->inputs().size() == 1,
              "undo reverts the complete planned connection");
    }
    for (const auto& observerType : {"Scope", "LiveOscilloscope"}) {
        DiagramScene observerScene;
        const auto source = observerScene.addElement(element("source", "Constant"), {40, 40});
        const auto observer = observerScene.addElement(element("observer", observerType), {400, 40});
        const int before = observerScene.undoStack()->count();
        check(observerScene.connectEnds(out(source), in(observer)).isEmpty(), "observer plus port connects");
        check(observerScene.undoStack()->count() == before + 1, "observer connection and port growth share one undo step");
        check(observerScene.signalWires().size() == 1 && observer->inputs().size() == 2,
              "observer connection grows its next input");
        observerScene.undoStack()->undo();
        check(observerScene.signalWires().empty() && observer->inputs().size() == 1,
              "undo removes observer wire and restores plus port together");
        observerScene.undoStack()->redo();
        check(observerScene.signalWires().size() == 1 && observer->inputs().size() == 2,
              "redo restores observer wire and port growth together");
        DiagramScene restored;
        reload(observerScene, restored);
        check(restored.signalWires().size() == 1 && restored.elementNode("observer")->inputs().size() == 2,
              "observer connection survives save and reopen");
    }
    {
        DiagramScene staleScene;
        const auto source = staleScene.addElement(element("source", "Constant"), {40, 40});
        const auto first = staleScene.addElement(element("first", "Gain"), {400, 40});
        const auto second = staleScene.addElement(element("second", "Gain"), {400, 240});
        check(staleScene.connectEnds(out(source), in(first)).isEmpty(), "stale-end fixture connects");
        const auto oldWire = wireInto(staleScene, first, 0);
        const auto oldEnd = WireEnd::onWire(oldWire, oldWire->pointsAbsolute().front());
        staleScene.deleteWire(oldWire);
        check(!staleScene.connectEnds(oldEnd, in(second)).isEmpty() && staleScene.signalWires().empty(),
              "a removed wire cannot become a new connection's junction");
        check(DiagramRouting(staleScene.signalWires(), {}).previewRoute(oldEnd, {}, {300, 300}, nullptr).isEmpty(),
              "route preview rejects a removed junction");
        const auto removedScope = staleScene.addElement(element("removed", "Scope"), {400, 440});
        removedScope->setSelected(true);
        staleScene.deleteSelection();
        check(!staleScene.connectEnds(out(source), in(removedScope)).isEmpty(),
              "a removed element cannot be a new connection's input");
    }

    // Deleting an intermediate branch reattaches its child to the surviving trunk.
    {
        DiagramScene removalScene;
        const auto source = removalScene.addElement(element("source", "Constant"), {40, 40});
        const auto first = removalScene.addElement(element("first", "Gain"), {400, 40});
        const auto second = removalScene.addElement(element("second", "Gain"), {400, 240});
        const auto third = removalScene.addElement(element("third", "Gain"), {400, 440});
        check(removalScene.connectEnds(out(source), in(first)).isEmpty(), "removal fixture trunk connects");
        check(removalScene.connectEnds(out(source), in(second)).isEmpty(), "removal fixture branch connects");
        const auto trunk = wireInto(removalScene, first, 0);
        const auto branch = wireInto(removalScene, second, 0);
        check(trunk && branch && branch->upstream.wire.lock() == trunk, "removal fixture has a branch");
        check(branch && branch->pointsAbsolute().size() >= 2, "removal fixture branch has a route");
        if (branch && branch->pointsAbsolute().size() >= 2) {
            check(removalScene.connectEnds(WireEnd::onWire(branch, branch->pointsAbsolute()[1]), in(third)).isEmpty(),
                  "removal fixture nested branch connects");
            const auto child = wireInto(removalScene, third, 0);
            check(child != nullptr, "removal fixture has a nested branch");
            if (child) {
                auto planned = WireRemovalPlanner(removalScene.signalWires()).plan({}, {branch});
                check(planned.removedWires.size() == 1 && planned.removedWires.front() == branch && planned.rehung.size() == 1 &&
                          planned.rehung.front().wire == child && planned.rehung.front().after.wire.lock() == trunk,
                      "removal planner rehangs a nested branch on the surviving trunk");
                check(removalScene.signalWires().size() == 3 && child->upstream.wire.lock() == branch,
                      "planning removal leaves the wire tree untouched");
                const int before = removalScene.undoStack()->count();
                removalScene.applyChange(planned, QStringLiteral("Delete wire"));
                check(removalScene.signalWires().size() == 2 && child->upstream.wire.lock() == trunk &&
                          removalScene.undoStack()->count() == before + 1,
                      "removal and rehang apply as one undo step");
                removalScene.undoStack()->undo();
                check(removalScene.signalWires().size() == 3 && child->upstream.wire.lock() == branch,
                      "undo restores the nested branch topology");
            }
        }
    }

    DiagramScene scene;
    auto& undo = *scene.undoStack();
    const auto c1 = scene.addElement(element("c1", "Constant", {{"value", 1.0}}), {40, 40});
    const auto c2 = scene.addElement(element("c2", "Constant", {{"value", 2.0}}), {40, 240});
    const auto gain = scene.addElement(element("g", "Gain", {{"factor", 2.0}}), {400, 40});
    const auto adder = scene.addElement(element("sum", "Adder"), {400, 240});
    const auto i16 = scene.addElement(element("i16", "Constant", {{"type", "I16"}}), {40, 440});
    const auto f32 = scene.addElement(element("f32", "Constant", {{"type", "F32"}}), {40, 640});
    const auto mix = scene.addElement(element("mix", "Adder"), {400, 540});
    check(scene.elementNodes().size() == 7, "elements added");

    // Rules.
    check(scene.connectEnds(out(c1), in(gain)).isEmpty(), "output to input connects");
    check(!scene.connectEnds(out(c1), out(c2)).isEmpty(), "two outputs are refused");
    check(!scene.connectEnds(in(gain), in(adder)).isEmpty(), "two inputs are refused");
    check(!scene.connectEnds(out(c2), in(gain)).isEmpty(), "an input fed twice is refused");
    const auto trunk = wireInto(scene, gain, 0);
    check(trunk && trunk->upstream.isOutput(), "the first wire of an output starts at the output");
    if (trunk && trunk->pointsAbsolute().size() >= 2) {
        const auto route = trunk->pointsAbsolute();
        const QPointF halfway = (route[0] + route[1]) / 2.0;
        const DiagramRouting routing(scene.signalWires(), {QRectF(halfway - QPointF(5, 5), QSizeF(10, 10))});
        check(routing.routeIsValid(*trunk, false), "saved route is structurally valid despite a new obstacle");
        check(!routing.routeIsValid(*trunk), "normal route validation detects a new obstacle");
    }
    check(!scene.connectEnds(out(c2), WireEnd::onWire(trunk, trunk->pointsAbsolute()[1])).isEmpty(),
          "an output onto a wire carrying another signal is refused");
    check(scene.connectEnds(in(mix, 0), out(i16)).isEmpty(), "input to output connects (drawn backwards)");
    check(!scene.connectEnds(out(f32), in(mix, 1)).isEmpty(), "incompatible types are refused (I16 and F32 into one Adder)");

    // Fan-out from an output: the second wire branches off the first.
    check(scene.connectEnds(out(c1), in(adder, 0)).isEmpty(), "a second wire from an output connects");
    const auto branch = wireInto(scene, adder, 0);
    check(branch && branch->upstream.isJunction() && branch->upstream.wire.lock() == trunk, "the second wire branches off the first");
    // A wire from a junction to an input.
    check(scene.connectEnds(WireEnd::onWire(trunk, trunk->pointsAbsolute()[1]), in(adder, 1)).isEmpty(), "a wire from a wire to an input connects");
    const std::set<std::string> expected{"c1:0->g:0", "c1:0->sum:0", "c1:0->sum:1", "i16:0->mix:0"};
    check(connections(scene) == expected, "connections follow the wire trees");
    checkRoutes(scene, "after connecting");

    // Deleting the first wire of an output keeps its other connections.
    scene.deleteWire(trunk);
    check(connections(scene) == std::set<std::string>{"c1:0->sum:0", "c1:0->sum:1", "i16:0->mix:0"}, "deleting a trunk keeps its branches");
    check(wireInto(scene, adder, 0)->upstream.isOutput(), "a branch becomes the first wire of the output");
    checkRoutes(scene, "after deleting a trunk");
    undo.undo();
    check(connections(scene) == expected, "undo restores the deleted trunk");
    check(wireInto(scene, adder, 0)->upstream.isJunction(), "undo hangs the branch on the trunk again");
    checkRoutes(scene, "after undo");

    // Deleting an element removes its wires; the nets it drove go with it.
    scene.clearSelection();
    c1->setSelected(true);
    scene.deleteSelection();
    check(connections(scene) == std::set<std::string>{"i16:0->mix:0"}, "deleting the driver removes its nets");
    undo.undo();
    check(connections(scene) == expected, "undo restores the element and its nets");

    // Port changes: three Adder inputs, then two again (the wire on the third goes).
    auto three = adder->element();
    three.params["weights"] = boost::json::array{1, 1, 1};
    scene.changeElement(adder, three);
    check(adder->inputs().size() == 3, "the Adder shows three inputs");
    check(scene.connectEnds(out(c2), in(adder, 2)).isEmpty(), "the new input connects");
    checkRoutes(scene, "after adding an input");
    auto two = adder->element();
    two.params["weights"] = boost::json::array{1, 1};
    scene.changeElement(adder, two);
    check(adder->inputs().size() == 2 && !connections(scene).contains("c2:0->sum:2"), "removing an input removes its wire");
    checkRoutes(scene, "after removing an input");

    // Moving an element reroutes its wires.
    undo.push(new QSchematic::Commands::ItemMove({gain}, QVector2D(0, 300)));
    checkRoutes(scene, "after moving an element");
    undo.undo();
    checkRoutes(scene, "after undoing the move");

    // User bends are kept by the router and by the file.
    const auto bent = wireInto(scene, adder, 1);
    scene.setUserBends(bent, {QPointF(320, 160)});
    check(bent->userBends.size() == 1, "the bend is set");
    checkRoutes(scene, "with a user bend");
    const auto beforeSave = connections(scene);
    DiagramScene reloaded;
    const auto saved = reload(scene, reloaded);
    check(connections(reloaded) == beforeSave, "connections survive save and reload");
    check(wireInto(reloaded, reloaded.elementNode("sum"), 1)->userBends == QVector<QPointF>{QPointF(320, 160)}, "bends survive save and reload");
    checkRoutes(reloaded, "after reload");
    for (const auto& wire : scene.signalWires()) {
        const auto twin = wireInto(reloaded, reloaded.elementNode(wire->downstream.node.lock()->id()), wire->downstream.index);
        check(twin && twin->pointsAbsolute() == wire->pointsAbsolute(), "routes survive save and reload");
    }

    // Elements of the reloaded diagram keep their identity.
    check(reloaded.elementNode("sum") && reloaded.elementNode("sum")->element().type == "Adder", "element identity survives");

    // A layout that does not match its schema is refused.
    {
        auto document = DiagramDocument::fromJson(saved.toJson());
        auto& schemaConnections = document.runtimeSchema.as_object()["connections"].as_array();
        schemaConnections.pop_back();
        DiagramScene refused;
        bool threw = false;
        try {
            SceneSerializer{}.deserialize(document, refused);
        } catch (const std::runtime_error&) {
            threw = true;
        }
        check(threw, "a wire the schema does not have is a load error");
    }

    // Port indices and numeric fields come from an untrusted file: a hostile
    // value is a load error, never millions of ports or undefined behaviour.
    {
        const std::vector<boost::json::value> hostilePorts{5000000, -1, 1e12, 2147483647, 1.5, "1"};
        for (const auto& port : hostilePorts) {
            auto document = DiagramDocument::fromJson(saved.toJson());
            document.runtimeSchema.as_object()["connections"].as_array().front().as_object()["to_port"] = port;
            DiagramScene refused;
            bool threw = false;
            try {
                SceneSerializer{}.deserialize(document, refused);
            } catch (const std::runtime_error&) {
                threw = true;
            }
            check(threw, ("a connection port of " + boost::json::serialize(port) + " is a load error").c_str());
        }
        const auto refusedField = [&saved](const char* key, boost::json::value value) {
            auto json = saved.toJson().as_object();
            if (std::string_view(key) == "probe_port")
                json["probes"] = boost::json::array{boost::json::object{{"element", "sum"}, {"port", value}}};
            else if (std::string_view(key) == "width_mm")
                json["sheet"] = boost::json::object{{"width_mm", value}};
            else
                json[key] = value;
            try {
                static_cast<void>(DiagramDocument::fromJson(json));
            } catch (const std::invalid_argument&) {
                return true;
            }
            return false;
        };
        check(refusedField("probe_port", 1e20) && refusedField("probe_port", -1), "an invalid probe port is refused");
        check(refusedField("width_mm", 0) && refusedField("width_mm", 1e300), "an invalid page size is refused");
    }

    // A plain schema is laid out and wired automatically, fan-out as branches.
    {
        DiagramScene laidOut;
        DiagramDocument document;
        document.runtimeSchema = boost::json::parse(R"({
            "name": "fanout",
            "elements": [
                { "id": "src", "type": "Constant" },
                { "id": "a", "type": "Gain" }, { "id": "b", "type": "Gain" }, { "id": "c", "type": "Gain" }
            ],
            "connections": [
                { "from_element": "src", "from_port": 0, "to_element": "a", "to_port": 0 },
                { "from_element": "src", "from_port": 0, "to_element": "b", "to_port": 0 },
                { "from_element": "src", "from_port": 0, "to_element": "c", "to_port": 0 }
            ]
        })");
        SceneSerializer{}.deserialize(document, laidOut);
        check(connections(laidOut).size() == 3, "a plain schema is wired");
        int branches = 0;
        for (const auto& wire : laidOut.signalWires()) {
            branches += wire->upstream.isJunction() ? 1 : 0;
        }
        check(branches == 2, "fan-out of a plain schema is one trunk and two branches");
        checkRoutes(laidOut, "plain schema");
    }

    // Gestures: drag from a port, click by click, bend dragging.
    {
        DiagramScene gestures;
        const auto a = gestures.addElement(element("a", "Constant"), {40, 40});
        const auto b = gestures.addElement(element("b", "Gain"), {400, 40});
        const auto c = gestures.addElement(element("c", "Gain"), {400, 300});
        const auto port = [](const std::shared_ptr<ElementNode>& node, const PortDirection direction) {
            return node->port(direction, 0)->scenePos();
        };

        drag(gestures, port(a, PortDirection::Output), port(b, PortDirection::Input));
        check(connections(gestures) == std::set<std::string>{"a:0->b:0"}, "dragging from an output to an input connects");
        drag(gestures, port(b, PortDirection::Output), port(a, PortDirection::Output));
        check(connections(gestures).size() == 1, "dragging from an output to an output connects nothing");

        // A click on a port starts drawing; a click on empty canvas is a bend;
        // a click on a wire ends at a junction.
        click(gestures, port(c, PortDirection::Input));
        check(gestures.mode() == DiagramScene::DrawMode, "a click on a port starts drawing");
        click(gestures, QPointF(300, 400));
        const auto trunkRoute = wireInto(gestures, b, 0)->pointsAbsolute();
        const QPointF onTrunk = trunkRoute[0] + QPointF(2 * kGridStep, 0);
        click(gestures, onTrunk);
        check(connections(gestures) == std::set<std::string>{"a:0->b:0", "a:0->c:0"}, "drawing from an input to a wire connects");
        const auto drawn = wireInto(gestures, c, 0);
        check(drawn && drawn->upstream.isJunction() && drawn->userBends == QVector<QPointF>{QPointF(300, 400)},
              "the drawn wire starts at the junction and keeps the clicked bend");
        gestures.handleKey(Qt::Key_Escape, Qt::NoModifier);
        check(gestures.mode() == QSchematic::Scene::NormalMode, "Escape leaves drawing");
        checkRoutes(gestures, "after drawing");

        // Dragging a segment of a selected wire places bends; undo removes them.
        const auto wire = wireInto(gestures, b, 0);
        gestures.clearSelection();
        wire->setSelected(true);
        const auto route = wire->pointsAbsolute();
        const QPointF middle = (route[0] + route[1]) / 2.0;
        drag(gestures, middle, middle + QPointF(0, -2 * kGridStep));
        check(!wire->userBends.isEmpty(), "dragging a segment places bends");
        checkRoutes(gestures, "after dragging a segment");
        gestures.undoStack()->undo();
        check(wire->userBends.isEmpty(), "undo removes the dragged bends");

        const auto routeBeforeCancel = wire->pointsAbsolute();
        const int undoBeforeCancel = gestures.undoStack()->count();
        const QPointF press = (routeBeforeCancel[0] + routeBeforeCancel[1]) / 2.0;
        mouse(gestures, QEvent::GraphicsSceneMousePress, press);
        mouse(gestures, QEvent::GraphicsSceneMouseMove, press + QPointF(0, -2 * kGridStep));
        gestures.handleKey(Qt::Key_Escape, Qt::NoModifier);
        mouse(gestures, QEvent::GraphicsSceneMouseRelease, press + QPointF(0, -2 * kGridStep));
        check(wire->userBends.isEmpty() && wire->pointsAbsolute() == routeBeforeCancel &&
                  gestures.undoStack()->count() == undoBeforeCancel,
              "Escape cancels a bend drag without an undo edit");
    }
    // A dragged segment never makes its wire loop: positions reachable only
    // by crossing or doubling back (here, behind the output port) are refused.
    {
        check(revisitedGridPoints({QPointF(0, 0), QPointF(60, 0), QPointF(60, 40), QPointF(40, 40), QPointF(40, -20)}) == 1,
              "a route crossing itself revisits a grid point");
        check(revisitedGridPoints({QPointF(0, 0), QPointF(60, 0), QPointF(60, 40), QPointF(100, 40)}) == 0,
              "a clean route revisits no grid point");
        check(tightUTurns({QPointF(0, 0), QPointF(60, 0), QPointF(60, 20), QPointF(20, 20), QPointF(20, 80)}) == 1,
              "a one-step hook is a tight U-turn");
        check(tightUTurns({QPointF(0, 0), QPointF(60, 0), QPointF(60, 100), QPointF(20, 100)}) == 0,
              "a wide U shape is not a tight U-turn");
        DiagramScene loops;
        const auto source = loops.addElement(element("source", "Constant"), {40, 40});
        const auto target = loops.addElement(element("target", "Gain"), {400, 240});
        check(loops.connectEnds(out(source), in(target)).isEmpty(), "loop fixture connects");
        const auto wire = wireInto(loops, target, 0);
        const auto route = wire->pointsAbsolute();
        int vertical = -1;
        for (int index = 1; index + 2 < route.size(); ++index)
            if (std::abs(route[index].x() - route[index + 1].x()) < 0.5) vertical = index;
        check(vertical > 0, "loop fixture has an inner vertical segment");
        if (vertical > 0) {
            const QPointF middle = snap((route[vertical] + route[vertical + 1]) / 2.0);
            const double portX = source->port(PortDirection::Output, 0)->scenePos().x();
            const auto dragAcross = [&](const double toX) {
                loops.clearSelection();
                wire->setSelected(true);
                const QPointF to(toX, middle.y());
                mouse(loops, QEvent::GraphicsSceneMousePress, middle);
                for (int k = 1; k <= 4; ++k) mouse(loops, QEvent::GraphicsSceneMouseMove, middle + (to - middle) * k / 4.0);
                mouse(loops, QEvent::GraphicsSceneMouseRelease, to);
            };
            const int edits = loops.undoStack()->index();
            dragAcross(portX - 3 * kGridStep);
            check(revisitedGridPoints(wire->pointsAbsolute()) == 0 && tightUTurns(wire->pointsAbsolute()) == 0,
                  "dragging a segment behind its port does not loop");
            checkRoutes(loops, "after dragging a segment behind its port");
            while (loops.undoStack()->index() > edits) loops.undoStack()->undo();
            dragAcross(middle.x() - kGridStep);
            check(onRoute(QPointF(middle.x() - kGridStep, middle.y()), wire->pointsAbsolute()) &&
                      revisitedGridPoints(wire->pointsAbsolute()) == 0,
                  "a clean segment position is still accepted");
        }
    }
    {
        DiagramScene resetGesture;
        const auto first = resetGesture.addElement(element("first", "Constant"), {40, 40});
        click(resetGesture, first->port(PortDirection::Output, 0)->scenePos());
        mouse(resetGesture, QEvent::GraphicsSceneMouseMove, {300, 200});
        check(resetGesture.mode() == DiagramScene::DrawMode, "drawing is active before clearing");
        resetGesture.clearDiagram();
        check(resetGesture.mode() == DiagramScene::NormalMode, "clearing a diagram leaves drawing mode");
        const auto source = resetGesture.addElement(element("source", "Constant"), {40, 40});
        const auto target = resetGesture.addElement(element("target", "Gain"), {400, 40});
        drag(resetGesture, source->port(PortDirection::Output, 0)->scenePos(), target->port(PortDirection::Input, 0)->scenePos());
        check(connections(resetGesture) == std::set<std::string>{"source:0->target:0"},
              "clearing during drawing removes transient gesture and preview state");
    }
    {
        DiagramScene moveGesture;
        const auto source = moveGesture.addElement(element("source", "Constant"), {40, 40});
        const auto target = moveGesture.addElement(element("target", "Gain"), {400, 40});
        check(moveGesture.connectEnds(out(source), in(target)).isEmpty(), "move gesture fixture connects");
        const QPointF before = target->pos();
        drag(moveGesture, before + QPointF(60, 40), before + QPointF(60, 100));
        check(target->pos() != before, "dragging an element moves it through the interaction controller");
        checkRoutes(moveGesture, "after an element drag");
    }
    {
        // A stale diagonal route (left by a drag before its re-route) must
        // not stall the router or the junction placement.
        WireRouter router(QRect(0, 0, 40, 40));
        router.addWire({QPoint(2, 2), QPoint(7, 5)}, 1);
        WireRouter::Request request;
        request.anchors = {QPoint(1, 10), QPoint(20, 10)};
        request.net = 2;
        check(router.route(request).size() >= 2, "a diagonal wire does not stall the router");

        DiagramScene stale;
        const auto source = stale.addElement(element("source", "Constant"), {40, 40});
        const auto a = stale.addElement(element("a", "Gain"), {400, 40});
        const auto b = stale.addElement(element("b", "Gain"), {400, 240});
        check(stale.connectEnds(out(source), in(a)).isEmpty(), "stale fixture: trunk");
        const auto trunk = wireInto(stale, a, 0);
        const auto route = trunk->pointsAbsolute();
        check(stale.connectEnds(WireEnd::onWire(trunk, (route[0] + route[1]) / 2.0), in(b)).isEmpty(), "stale fixture: branch");
        trunk->setRoute({route.front(), route.back() + QPointF(0, 3 * kGridStep)});
        std::vector<QRectF> rects;
        for (const auto& node : stale.elementNodes()) rects.emplace_back(node->pos(), node->size());
        DiagramRouting(stale.signalWires(), rects).repairRoutes({wireInto(stale, b, 0).get()}, {});
        check(true, "a branch on a diagonal trunk is placed without stalling");
    }
    {
        // A port may drive several wire trees (files store them so). Dragging
        // their element keeps every one of them on the port and orthogonal,
        // they route as one net (no detours around each other), and undo and
        // redo give back exactly the routes before and after the drag,
        // including a wire of another net that the drop pushed aside.
        DiagramScene fanOut;
        const auto source = fanOut.addElement(element("source", "Constant"), {40, 40});
        const auto a = fanOut.addElement(element("a", "Gain"), {400, 0});
        const auto b = fanOut.addElement(element("b", "Gain"), {400, 200});
        const auto far = fanOut.addElement(element("far", "Constant"), {-400, 400});
        const auto sink = fanOut.addElement(element("sink", "Gain"), {400, 400});
        for (const auto& target : {a, b}) {
            auto wire = std::make_shared<SignalWire>();
            wire->upstream = out(source);
            wire->downstream = in(target);
            fanOut.addWireItem(wire);
        }
        check(fanOut.connectEnds(out(far), in(sink)).isEmpty(), "fan-out fixture: other net");
        fanOut.rerouteAll();
        checkRoutes(fanOut, "fan-out trees");
        for (const auto& wire : fanOut.signalWires()) {
            const auto points = wire->pointsAbsolute();
            check(revisitedGridPoints(points) == 0 && tightUTurns(points) == 0 && points.size() <= 4,
                  "wires of one port do not detour around each other");
        }
        auto routes = [&] {
            std::map<const SignalWire*, QVector<QPointF>> result;
            for (const auto& wire : fanOut.signalWires()) result[wire.get()] = wire->pointsAbsolute();
            return result;
        };
        const auto before = routes();
        const QPointF grab = source->pos() + QPointF(60, 40);
        const QPointF drop = grab + QPointF(0, 17 * kGridStep);
        mouse(fanOut, QEvent::GraphicsSceneMousePress, grab);
        mouse(fanOut, QEvent::GraphicsSceneMouseMove, grab + QPointF(0, 3 * kGridStep));
        const QPointF port = source->port(PortDirection::Output, 0)->scenePos();
        for (const auto& wire : fanOut.signalWires()) {
            if (!wire->upstream.sameAs(out(source))) continue;
            const auto points = wire->pointsAbsolute();
            check(!points.isEmpty() && QLineF(points.front(), port).length() < 0.5, "during a drag every wire on the port follows it");
            for (int index = 0; index + 1 < points.size(); ++index) {
                check(std::abs(points[index].x() - points[index + 1].x()) < 0.5 || std::abs(points[index].y() - points[index + 1].y()) < 0.5,
                      "during a drag the wires stay orthogonal");
            }
        }
        mouse(fanOut, QEvent::GraphicsSceneMouseMove, drop);
        mouse(fanOut, QEvent::GraphicsSceneMouseRelease, drop);
        checkRoutes(fanOut, "after dropping onto another net's wire");
        const auto after = routes();
        check(after.at(wireInto(fanOut, sink, 0).get()) != before.at(wireInto(fanOut, sink, 0).get()), "the drop pushes the other wire aside");
        fanOut.undoStack()->undo();
        check(source->pos() == grab - QPointF(60, 40), "undo moves the element back");
        check(routes() == before, "undo restores every route of before the drag");
        fanOut.undoStack()->redo();
        check(routes() == after, "redo restores every route of after the drag");
    }
    {
        // Trees of one port are one net for the router: a tree routed after
        // others of its port goes the direct way rather than around them.
        DiagramScene oneNet;
        const auto source = oneNet.addElement(element("source", "Constant"), {400, 300});
        const auto left = oneNet.addElement(element("left", "Gain"), {0, 0});
        const auto lower = oneNet.addElement(element("lower", "Gain"), {0, 160});
        const auto right = oneNet.addElement(element("right", "Gain"), {800, 0});
        for (const auto& target : {left, lower, right}) {
            auto wire = std::make_shared<SignalWire>();
            wire->upstream = out(source);
            wire->downstream = in(target);
            oneNet.addWireItem(wire);
        }
        oneNet.rerouteAll();
        checkRoutes(oneNet, "trees of one port");
        check(wireInto(oneNet, right, 0)->pointsAbsolute().size() == 4, "a later tree of a port takes the direct route");
    }
    {
        // A move repairs the routes it could have broken, not older ones: a
        // saved route over another element (kept on load) stays as it is.
        DiagramScene older;
        const auto from = older.addElement(element("from", "Constant"), {0, 0});
        const auto to = older.addElement(element("to", "Gain"), {600, 0});
        const auto under = older.addElement(element("under", "Gain"), {300, -20});
        const auto mover = older.addElement(element("mover", "Constant"), {0, 400});
        check(older.connectEnds(out(from), in(to)).isEmpty(), "older-route fixture connects");
        const auto wire = wireInto(older, to, 0);
        const QVector<QPointF> saved{wire->pointsAbsolute().front(), wire->pointsAbsolute().back()};
        check(saved.front().y() == saved.back().y(), "older-route fixture: a straight saved route");
        wire->setRoute(saved);
        const QPointF grab = mover->pos() + QPointF(60, 40);
        drag(older, grab, grab + QPointF(3 * kGridStep, 2 * kGridStep));
        check(mover->pos() != QPointF(0, 400), "the unrelated element moves");
        check(wire->pointsAbsolute() == saved, "moving an element leaves an older route over another element alone");
        older.undoStack()->undo();
        drag(older, under->pos() + QPointF(60, 40), under->pos() + QPointF(60, 40 + kGridStep));
        check(wire->pointsAbsolute() != saved, "moving the element under a route repairs that route");
        checkRoutes(older, "after moving the element under a route");
    }
    {
        // A route along an element's edge passes its ports and looks connected
        // to them: it is not valid (and is re-routed), unlike a route that
        // touches elements only at its own ports.
        DiagramScene edge;
        const auto from = edge.addElement(element("from", "Constant"), {0, 0});
        const auto to = edge.addElement(element("to", "Gain"), {600, 400});
        const auto block = edge.addElement(element("block", "Gain"), {240, 100});
        check(edge.connectEnds(out(from), in(to)).isEmpty(), "edge fixture connects");
        const auto wire = wireInto(edge, to, 0);
        std::vector<QRectF> rects;
        for (const auto& node : edge.elementNodes()) rects.emplace_back(node->pos(), node->size());
        const DiagramRouting routing(edge.signalWires(), rects);
        check(routing.routeIsValid(*wire), "a routed wire touches elements only at its ports");
        const QPointF start = wire->pointsAbsolute().front();
        const QPointF end = wire->pointsAbsolute().back();
        const double edgeX = block->pos().x() + block->size().width();
        wire->setRoute({start, QPointF(edgeX, start.y()), QPointF(edgeX, end.y()), end});
        check(!routing.routeIsValid(*wire), "a route along an element's edge is not valid");
    }

#ifdef S7_TEST_NOISE_PLUGIN_DIR
    // Element types and plugins: a required plugin is searched for on load,
    // and what cannot be found is reported.
    {
        std::ostringstream quiet;
        s7::PluginLoader loader({S7_TEST_NOISE_PLUGIN_DIR}, quiet);
        auto parse = [](const char* text) { return boost::json::parse(text).as_object(); };
        const auto noise = parse(R"({"name": "n", "elements": [ { "id": "w", "type": "WhiteNoiseGenerator" }, { "id": "g", "type": "Gain" } ],
                                     "requires": [ { "plugin": "s7noise", "version": "1.0.0", "elements": ["WhiteNoiseGenerator"] } ]})");
        auto found = s7studio::ensureElementTypes(noise, loader, registry);
        check(found.errors.empty() && registry.find("WhiteNoiseGenerator"), "a required plugin is found in the search paths and loaded");
        const auto requirements = s7studio::pluginRequirements(noise, loader);
        check(requirements.size() == 1 && requirements[0].as_object().at("plugin") == "s7noise" &&
                  requirements[0].as_object().at("elements") == boost::json::array{"WhiteNoiseGenerator"},
              "requirements list the plugin and the element types taken from it (base elements are not listed)");
        const auto nested = parse(R"({"name": "n", "elements": [ { "id": "lib", "type": "MyLib",
                                      "schema": { "elements": [ { "id": "w", "type": "WhiteNoiseGenerator" } ] } } ]})");
        check(s7studio::pluginRequirements(nested, loader).size() == 1, "requirements include nested schemas");

        auto missingPlugin = s7studio::ensureElementTypes(
            parse(R"({"elements": [ { "id": "f", "type": "Fancy" } ], "requires": [ { "plugin": "s7missing", "elements": ["Fancy"] } ]})"),
            loader, registry);
        check(missingPlugin.errors.size() == 1 && missingPlugin.errors[0].contains("s7missing") && missingPlugin.elementProblems.contains("f"),
              "a plugin that cannot be found is reported for its elements");
        auto missingElement = s7studio::ensureElementTypes(
            parse(R"({"elements": [ { "id": "f", "type": "Fancy" } ], "requires": [ { "plugin": "s7noise", "elements": ["Fancy"] } ]})"),
            loader, registry);
        check(missingElement.errors.size() == 1 && missingElement.errors[0].contains("does not provide"),
              "an element type the plugin does not provide is reported");
        auto unknown = s7studio::ensureElementTypes(parse(R"({"elements": [ { "id": "x", "type": "Nope" } ]})"),
                                                    loader, registry);
        check(unknown.errors.size() == 1 && unknown.elementProblems.contains("x"),
              "an unknown type without a plugin is reported");
        auto version = s7studio::ensureElementTypes(
            parse(R"({"elements": [ { "id": "w", "type": "WhiteNoiseGenerator" } ],
                      "requires": [ { "plugin": "s7noise", "version": "0.0.1", "elements": ["WhiteNoiseGenerator"] } ]})"),
            loader, registry);
        check(version.errors.empty() && version.warnings.size() == 1, "another plugin version is a warning");
    }
#endif

    for (const auto bounds : {QRect(0, 0, 65536, 65536), QRect(0, 0, 2000, 2000), QRect(0, 0, 0, 1)}) {
        bool rejected = false;
        try { s7studio::diagram::WireRouter router(bounds); }
        catch (const std::invalid_argument&) { rejected = true; }
        check(rejected, "Oversized routing grids fail before allocation");
    }
    {
        // IN02 without s7spectral: the unavailable ArgMax feeds only a Scope,
        // so only the diagram's wires name its outputs. It must still open.
        const auto unavailable = [](const char* type, int port) {
            return s7studio::diagram::DiagramDocument::fromJson(boost::json::parse(std::string(R"({"schema":{"name":"plugin_missing","elements":[{"id":"c","type":"Constant"},{"id":"peak","type":")") + type +
                R"("}],"connections":[{"from_element":"c","from_port":0,"to_element":"peak","to_port":0}]},"diagram":{"nodes":[{"id":"c","position":[2,2]},{"id":"peak","position":[20,2]},{"id":"scope","position":[40,2],"observer":true,"type":"Scope","params":{"channel_count":2}}],"wires":[{"id":"w1","from":{"port":["c","out",0]},"to":{"port":["peak","in",0]},"bends":[]},{"id":"w2","from":{"port":["peak","out",)" +
                std::to_string(port) + R"(]},"to":{"port":["scope","in",1]},"bends":[]}]}})"));
        };
        s7studio::diagram::DiagramScene staging;
        std::string problem;
        try { s7studio::diagram::SceneSerializer{}.deserialize(unavailable("UnloadedArgMax", 1), staging); }
        catch (const std::exception& ex) { problem = ex.what(); }
        check(problem.empty() && staging.elementNode("peak") && staging.elementNode("peak")->outputs().size() == 2,
              "an unavailable type shows the output ports its wires name: " + problem);
        s7studio::diagram::DiagramScene known;
        bool rejected = false;
        try { s7studio::diagram::SceneSerializer{}.deserialize(unavailable("Gain", 3), known); }
        catch (const std::exception&) { rejected = true; }
        check(rejected, "a wire from a port a known type lacks is still refused");
    }
    {
        auto document = s7studio::diagram::DiagramDocument::fromJson(boost::json::parse(R"({"schema":{"name":"large","elements":[{"id":"c","type":"Constant"}],"connections":[]},"diagram":{"nodes":[{"id":"c","position":[1e100,0]}]}})"));
        s7studio::diagram::DiagramScene staging;
        bool rejected = false;
        try { s7studio::diagram::SceneSerializer{}.deserialize(document, staging); }
        catch (const std::exception&) { rejected = true; }
        check(rejected, "Extreme saved coordinates fail without numeric conversion overflow");
    }
    std::cout << (failures == 0 ? "diagram test: OK\n" : "diagram test: FAILED\n");
    return failures == 0 ? 0 : 1;
}
