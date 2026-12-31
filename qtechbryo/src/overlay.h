#pragma once

#include <QObject>
#include <QWindow>

// Lets QML put a window over everything else, along the bottom of the screen
// the user is on, without it taking the keyboard.
class Overlay : public QObject {
    Q_OBJECT

public:
    using QObject::QObject;
    // Called before the window is first shown.
    Q_INVOKABLE void prepare(QWindow *window, int margin);
};
