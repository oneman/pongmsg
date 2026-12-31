#include "overlay.h"

#include <LayerShellQt/Window>
#include <QGuiApplication>
#include <QMargins>

void Overlay::prepare(QWindow *window, int margin) {
    // Layer surfaces only exist on Wayland; the tests draw offscreen.
    if (!window || !QGuiApplication::platformName().startsWith("wayland"))
        return;
    using Layer = LayerShellQt::Window;
    Layer *layer = Layer::get(window);
    layer->setScope("qtechbryo");
    layer->setLayer(Layer::LayerOverlay);
    layer->setAnchors({Layer::AnchorLeft, Layer::AnchorRight, Layer::AnchorBottom});
    layer->setMargins(QMargins(margin, margin, margin, margin));
    layer->setKeyboardInteractivity(Layer::KeyboardInteractivityNone);
    layer->setWantsToBeOnActiveScreen(true);
}
