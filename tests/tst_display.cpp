#include "engine/wpeplatform.h"
#include "engine/waylandsubsurface.h"

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <libdrm/drm_fourcc.h>
#include <QOpenGLFunctions>
#include <QSemaphore>
#include <QtTest>
#include <unistd.h>

using namespace omaweb;

namespace {
// No GPU required. Exercise the real WPEDisplay cache and dispose against
// a single Qt-owned handle, including the lazy preferred-format query.
int terminated = 0;
EGLDisplay sharedDisplay = &terminated;
constexpr EGLuint64KHR modifier = 0x0100000000000002ULL;
int images = 0;
int bindings = 0;

EGLBoolean device(EGLDisplay display, EGLint name, EGLAttrib *result)
{
    *result = 1;
    return display == sharedDisplay && name == EGL_DEVICE_EXT;
}

const char *deviceString(EGLDeviceEXT, EGLint key)
{
    if (key == EGL_EXTENSIONS)
        return "EGL_EXT_device_drm EGL_EXT_device_drm_render_node";
    return key == EGL_DRM_RENDER_NODE_FILE_EXT ? "/dev/dri/renderD128" : "/dev/dri/card0";
}

EGLBoolean formats(EGLDisplay, EGLint size, EGLint *out, EGLint *n)
{
    *n = 2;
    if (size >= 2) {
        out[0] = DRM_FORMAT_ARGB8888;
        out[1] = DRM_FORMAT_XRGB8888;
    }
    return EGL_TRUE;
}

EGLBoolean modifiers(EGLDisplay, EGLint format, EGLint size, EGLuint64KHR *out, EGLBoolean *, EGLint *n)
{
    *n = format == DRM_FORMAT_XRGB8888 ? 1 : 0;
    if (*n && size)
        *out = modifier;
    return EGL_TRUE;
}

EGLImageKHR createImage(EGLDisplay d, EGLContext ctx, EGLenum type, EGLClientBuffer client, const EGLint *attrs)
{
    if (d != sharedDisplay || ctx || type != EGL_LINUX_DMA_BUF_EXT || client)
        return EGL_NO_IMAGE_KHR;
    QMap<EGLint, EGLint> values;
    for (; *attrs != EGL_NONE; attrs += 2)
        values.insert(attrs[0], attrs[1]);
    if (values.value(EGL_WIDTH) != 8 || values.value(EGL_HEIGHT) != 4
        || values.value(EGL_LINUX_DRM_FOURCC_EXT) != DRM_FORMAT_XRGB8888
        || values.value(EGL_DMA_BUF_PLANE0_FD_EXT, -1) < 0 || values.value(EGL_DMA_BUF_PLANE0_PITCH_EXT) != 32
        || values.value(EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT) != EGLint(modifier)
        || values.value(EGL_DMA_BUF_PLANE0_MODIFIER_HI_EXT) != EGLint(modifier >> 32))
        return EGL_NO_IMAGE_KHR;
    ++images;
    return &images;
}

void bindImage(unsigned target, EGLImageKHR image)
{
    if (target == GL_TEXTURE_2D && image == &images && images == 1)
        ++bindings;
}

EGLBoolean destroyImage(EGLDisplay d, EGLImageKHR image)
{
    if (d != sharedDisplay || image != &images)
        return EGL_FALSE;
    --images;
    return EGL_TRUE;
}
}

// Interpose only in this test executable. WPE 2.54 dispatches through
// libepoxy function pointers, whereas Qt uses the EGL entry points.
extern "C" {
EGLBoolean eglTerminate(EGLDisplay display)
{
    if (display == sharedDisplay)
        ++terminated;
    return EGL_TRUE;
}
EGLBoolean (*epoxy_eglTerminate)(EGLDisplay) = eglTerminate;
EGLBoolean (*epoxy_eglInitialize)(EGLDisplay, EGLint *, EGLint *) =
    [](EGLDisplay, EGLint *, EGLint *) -> EGLBoolean { return EGL_TRUE; };

EGLDisplay eglGetCurrentDisplay() { return sharedDisplay; }
const char *eglQueryString(EGLDisplay display, EGLint)
{
    return display ? "EGL_EXT_image_dma_buf_import_modifiers" : "EGL_EXT_device_query";
}

__eglMustCastToProperFunctionPointerType eglGetProcAddress(const char *name)
{
    using Proc = __eglMustCastToProperFunctionPointerType;
    if (!strcmp(name, "eglQueryDisplayAttribEXT")) return Proc(device);
    if (!strcmp(name, "eglQueryDeviceStringEXT")) return Proc(deviceString);
    if (!strcmp(name, "eglQueryDmaBufFormatsEXT")) return Proc(formats);
    if (!strcmp(name, "eglQueryDmaBufModifiersEXT")) return Proc(modifiers);
    if (!strcmp(name, "eglCreateImageKHR")) return Proc(createImage);
    if (!strcmp(name, "eglDestroyImageKHR")) return Proc(destroyImage);
    if (!strcmp(name, "glEGLImageTargetTexture2DOES")) return Proc(bindImage);
    return nullptr;
}
}

class DisplayTest : public QObject
{
    Q_OBJECT
private Q_SLOTS:
    void sharedEglSurvivesReopen()
    {
        for (int i = 0; i < 4; ++i) {
            QString error;
            auto *d = createDisplay(RenderMode::OpenGL, sharedDisplay, nullptr, &error);
            QVERIFY2(d, qPrintable(error));
            QCOMPARE(wpe_display_get_primary(), d);
            QVERIFY(displayHasDrmDevice(d));
            auto *formats = wpe_display_get_preferred_buffer_formats(d);
            QVERIFY(formats);
            QCOMPARE(wpe_buffer_formats_get_group_n_formats(formats, 0), 2u);
            auto *implicit = wpe_buffer_formats_get_format_modifiers(formats, 0, 0);
            auto *explicitMods = wpe_buffer_formats_get_format_modifiers(formats, 0, 1);
            QCOMPARE(g_array_index(implicit, guint64, 0), DRM_FORMAT_MOD_INVALID);
            QCOMPARE(g_array_index(explicitMods, guint64, 0), modifier);
            QVERIFY(wpe_display_get_clipboard(d));
            int fds[2];
            QCOMPARE(pipe(fds), 0);
            close(fds[1]);
            guint32 offset = 0, stride = 32;
            auto *buffer = wpe_buffer_dma_buf_new(d, 8, 4, DRM_FORMAT_XRGB8888, 1, fds, &offset, &stride, modifier);
            QVERIFY(buffer);
            QVERIFY2(bindDmaBuf(buffer, &error), qPrintable(error));
            QCOMPARE(bindings, i + 1);
            QCOMPARE(images, 0);
            g_object_unref(buffer);
            const auto borrowed = wpe_display_get_egl_display(d, nullptr);
            g_object_unref(d);
            QCOMPARE(terminated, 0);
            QVERIFY(!borrowed);
            QVERIFY(!wpe_display_get_primary());
        }
    }

    void lateReleaseDoesNotClearNewPrimary()
    {
        WaylandDisplay wayland;
        wayland.device = wpe_drm_device_new("/dev/dri/card0", "/dev/dri/renderD128");
        auto *builder = wpe_buffer_formats_builder_new(wayland.device);
        wpe_buffer_formats_builder_append_group(builder, wayland.device, WPE_BUFFER_FORMAT_USAGE_RENDERING);
        wpe_buffer_formats_builder_append_format(builder, DRM_FORMAT_XRGB8888, modifier);
        wayland.formats = wpe_buffer_formats_builder_end(builder);
        for (auto mode : {RenderMode::Software, RenderMode::WaylandSubsurface}) {
            WPEDisplay *previous = nullptr;
            for (int i = 0; i < 4; ++i) {
                auto *d = createDisplay(mode, nullptr, mode == RenderMode::Software ? nullptr : &wayland, nullptr);
                QVERIFY(d);
                g_clear_object(&previous);
                QCOMPARE(wpe_display_get_primary(), d);
                QVERIFY(!wpe_display_get_egl_display(d, nullptr));
                auto *view = wpe_view_new(d);
                QVERIFY(view);
                if (mode == RenderMode::WaylandSubsurface) {
                    QCOMPARE(wpe_display_get_preferred_buffer_formats(d), wayland.formats);
                    QCOMPARE(wpe_display_get_drm_device(d), wayland.device);
                    auto *screen = wpe_display_get_screen(d, 0);
                    QVERIFY(screen);
                    auto *observer = wpe_screen_get_sync_observer(screen);
                    QSemaphore ticks;
                    setScreenVisible(d, false);
                    const auto id = wpe_screen_sync_observer_add_callback(observer, [](WPEScreenSyncObserver *, gpointer data) {
                        static_cast<QSemaphore *>(data)->release();
                    }, &ticks, nullptr);
                    const bool hiddenTick = ticks.tryAcquire(1, 40);
                    setScreenVisible(d, true);
                    screenFrameRequested(d, view);
                    screenFrameFinished(d, view, 1);
                    const bool visibleTick = ticks.tryAcquire(1, 1000);
                    stopScreenClock(d);
                    wpe_screen_sync_observer_remove_callback(observer, id);
                    QVERIFY(!hiddenTick);
                    QVERIFY(visibleTick);
                } else {
                    QVERIFY(!displayHasDrmDevice(d));
                }
                g_object_unref(view);
                previous = d;
            }
            g_clear_object(&previous);
            QVERIFY(!wpe_display_get_primary());
            QCOMPARE(terminated, 0);
        }
        // The stub Wayland backend has a default destructor.
        g_clear_object(&wayland.formats);
        wpe_drm_device_unref(wayland.device);
        wayland.device = nullptr;
    }
};

QTEST_MAIN(DisplayTest)
#include "tst_display.moc"
