# X11 libraries already used by the desktop stack; no dependency on Qt private
# APIs. Other build hosts retain the non-grabbing panel with explicit dismissal.
unix:!macx:packagesExist(x11 xi) {
    CONFIG += link_pkgconfig
    PKGCONFIG += x11 xi
    DEFINES += CODEXBAR_X11_POINTER_OBSERVER
}
