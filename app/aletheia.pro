QT += core gui widgets

TARGET = aletheia-gui
TEMPLATE = app
CONFIG += c++17 release warn_on
DESTDIR = $$PWD/../build
OBJECTS_DIR = $$PWD/../build/app-obj
MOC_DIR = $$PWD/../build/app-moc

SOURCES += \
    main.cpp \
    mainwindow.cpp \
    verificationtab.cpp \
    custodytab.cpp \
    acquisitiontab.cpp

HEADERS += \
    mainwindow.h \
    verificationtab.h \
    custodytab.h \
    acquisitiontab.h
