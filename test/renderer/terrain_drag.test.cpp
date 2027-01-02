#include <mln/test/util.hpp>
#include <mln/test/stub_file_source.hpp>
#include <mln/test/stub_map_observer.hpp>
#include <mln/test/map_adapter.hpp>

#include <mln/gfx/headless_frontend.hpp>
#include <mln/map/camera.hpp>
#include <mln/map/map_options.hpp>
#include <mln/map/mode.hpp>
#include <mln/style/style.hpp>
#include <mln/util/image.hpp>
#include <mln/util/run_loop.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <functional>
#include <limits>
#include <numbers>
#include <optional>
#include <thread>

using namespace mln;

namespace {

const LatLng start{49.1795, 20.0881};

double mercatorY(double latitude) {
    return (1.0 - std::asinh(std::tan(util::deg2rad(latitude))) / std::numbers::pi) / 2.0;
}

// Metres north of the start, for a mercator y of 0..1.
double northOfStart(double y) {
    return (mercatorY(start.latitude()) - y) * util::M2PI * util::EARTH_RADIUS_M * std::cos(util::deg2rad(start.latitude()));
}

using Ground = std::function<double(double north)>;

// A 3D map, its centre riding the ground, over ground whose height depends only on how far north it is.
struct DragTest {
    util::RunLoop loop;
    std::shared_ptr<StubFileSource> fileSource = std::make_shared<StubFileSource>(ResourceOptions::Default(),
                                                                                  ClientOptions());
    StubMapObserver observer;
    bool idle = false;
    Ground ground;
    HeadlessFrontend frontend{{360, 756}, 1};
    MapAdapter map;

    DragTest(Ground ground_, double zoom, double pitch = 60.0)
        : ground(std::move(ground_)),
          map(frontend,
              observer,
              fileSource,
              MapOptions().withMapMode(MapMode::Continuous).withSize(frontend.getSize())) {
        observer.didBecomeIdleCallback = [this] {
            idle = true;
        };
        fileSource->tileResponse = [this](const Resource& resource) {
            constexpr uint32_t size = 256;
            const auto& tile = *resource.tileData;
            PremultipliedImage image({size, size});
            for (uint32_t y = 0; y < size; ++y) {
                const double v = ground(northOfStart((tile.y + (y + 0.5) / size) / std::exp2(tile.z))) + 32768.0;
                for (uint32_t x = 0; x < size; ++x) {
                    uint8_t* px = image.data.get() + (y * size + x) * 4;
                    px[0] = static_cast<uint8_t>(static_cast<int>(v) / 256);
                    px[1] = static_cast<uint8_t>(static_cast<int>(v) % 256);
                    px[2] = static_cast<uint8_t>((v - std::floor(v)) * 256);
                    px[3] = 255;
                }
            }
            Response res;
            res.data = std::make_shared<std::string>(encodePNG(image));
            return res;
        };
        map.setCenterClampedToGround(true);
        map.getStyle().loadJSON(R"STYLE({
          "version": 8,
          "sources": {"dem": {"type": "raster-dem", "tiles": ["http://example.com/dem/{z}/{x}/{y}.png"],
                              "encoding": "terrarium", "maxzoom": 13, "tileSize": 256}},
          "terrain": {"source": "dem"},
          "layers": [{"id": "background", "type": "background"}]
        })STYLE");
        map.jumpTo(CameraOptions().withCenter(start).withZoom(zoom).withPitch(pitch).withBearing(0.0));
        EXPECT_TRUE(rest());
    }

    void frame() {
        loop.runOnce();
        frontend.renderFrame();
        loop.runOnce();
    }

    bool rest() {
        idle = false;
        map.triggerRepaint();
        for (int i = 0; i < 400 && !idle; ++i) {
            frame();
            std::this_thread::sleep_for(Milliseconds(2));
        }
        return idle;
    }

    LatLngAltitude eye() const { return *map.getFreeCameraOptions().getLocation(); }
    double eyeNorth() const { return northOfStart(mercatorY(eye().location.latitude())); }
    double centerAltitude() const { return map.getCameraOptions().centerAltitude.value_or(0.0); }
    double groundAtCenter() const {
        return ground(northOfStart(mercatorY(map.getCameraOptions().center->latitude())));
    }

    // One finger down the screen, as the platforms' gesture code drives the map; `each` after every frame.
    void drag(int steps, double pixels, const std::function<void()>& each) {
        map.setGestureInProgress(true);
        map.cancelTransitions();
        map.anchorCenterOnTerrain();
        for (int i = 0; i < steps; ++i) {
            map.moveBy({0.0, pixels});
            frame();
            each();
        }
        map.setGestureInProgress(false);
    }
};

double ridges(double north) {
    return 1500.0 + 600.0 * std::sin(north / 400.0);
}

} // namespace

// The camera followed the ground under the centre during a drag, up and down by over a kilometre over the Tatras.
TEST(TerrainDrag, TheCameraKeepsItsHeight) {
    DragTest test(ridges, 13.0);
    double low = test.eye().altitude, high = low, lowGround = test.groundAtCenter(), highGround = lowGround;
    const auto look = [&] {
        low = std::min(low, test.eye().altitude);
        high = std::max(high, test.eye().altitude);
        lowGround = std::min(lowGround, test.groundAtCenter());
        highGround = std::max(highGround, test.groundAtCenter());
    };
    std::optional<double> held;
    test.drag(40, 8.0, [&] {
        look();
        if (!held) held = test.centerAltitude();
        EXPECT_DOUBLE_EQ(*held, test.centerAltitude());
    });
    EXPECT_GT(highGround - lowGround, 800.0) << "the drag crosses ridges";
    // A few metres are Mercator's: a zoom is a slightly different distance further north.
    EXPECT_LT(high - low, 5.0) << "during the drag";

    // Letting go puts the centre on the ground without moving the camera, and the map comes to rest.
    const auto released = test.eye();
    const double north = test.eyeNorth();
    EXPECT_TRUE(test.rest());
    EXPECT_NEAR(released.altitude, test.eye().altitude, 2.0);
    EXPECT_NEAR(north, test.eyeNorth(), 5.0);
}

// On gentle ground the centre ends on it, so the centre a link or a tool reads is the place looked at.
TEST(TerrainDrag, TheCenterEndsOnTheGround) {
    DragTest test([](double north) { return 1500.0 + 300.0 * std::sin(north / 2500.0); }, 13.0);
    test.drag(40, 8.0, [] {});
    EXPECT_TRUE(test.rest());
    EXPECT_NEAR(test.groundAtCenter(), test.centerAltitude(), 15.0);
}

// The glide after a flick is a transition: following the ground cancelled it, or carried the camera up and down.
TEST(TerrainDrag, AFlickGlidesLevel) {
    DragTest test(ridges, 13.0);
    test.drag(3, 8.0, [] {});
    const double height = test.eye().altitude, from = test.eyeNorth();
    test.map.moveBy({0.0, 200.0}, AnimationOptions(Milliseconds(300)));
    const double target = [&] {
        DragTest still(ridges, 13.0);
        still.drag(3, 8.0, [] {});
        still.map.moveBy({0.0, 200.0});
        return still.eyeNorth();
    }();
    const auto until = Clock::now() + Milliseconds(600);
    double worst = 0.0;
    while (Clock::now() < until) {
        test.frame();
        worst = std::max(worst, std::abs(test.eye().altitude - height));
    }
    EXPECT_LT(worst, 2.0);
    EXPECT_GT(std::abs(target - from), 500.0);
    EXPECT_NEAR(test.eyeNorth(), target, 20.0) << "the glide runs to its end";
    EXPECT_TRUE(test.rest());
}

// Keeping its height, a drag would carry a low camera into higher ground: it is lifted there, and only there.
TEST(TerrainDrag, TheCameraStaysOutOfTheMountain) {
    const Ground wall = [](double north) { return 1000.0 + util::clamp((-north - 1500.0) * 0.8, 0.0, 1500.0); };
    DragTest test(wall, 15.0);
    double nearest = std::numeric_limits<double>::max(), furthest = 0.0;
    test.drag(55, -30.0, [&] {
        nearest = std::min(nearest, test.eye().altitude - wall(test.eyeNorth()));
        furthest = std::min(furthest, test.eyeNorth());
    });
    EXPECT_LT(furthest, -2500.0) << "the drag reaches the wall";
    EXPECT_GT(nearest, 0.0);
    EXPECT_TRUE(test.rest());
    EXPECT_GT(test.eye().altitude - wall(test.eyeNorth()), 0.0);
}

// A camera the app places keeps the centre and zoom asked for, at the ground's height there; also at the end of an animation.
TEST(TerrainDrag, TheAppsCameraGoesWhereAsked) {
    DragTest test(ridges, 13.0);
    test.drag(20, 8.0, [] {});
    const LatLng there{49.20, 20.10};
    for (const int duration : {0, 200}) {
        test.map.easeTo(CameraOptions().withCenter(duration ? there : start).withZoom(13.5),
                        AnimationOptions(Milliseconds(duration)));
        const auto until = Clock::now() + Milliseconds(900);
        while (Clock::now() < until) test.frame();
        EXPECT_TRUE(test.rest());
        const auto camera = test.map.getCameraOptions();
        EXPECT_NEAR((duration ? there : start).latitude(), camera.center->latitude(), 1e-6);
        EXPECT_NEAR(13.5, *camera.zoom, 1e-6);
        EXPECT_NEAR(test.groundAtCenter(), test.centerAltitude(), 15.0);
    }
}
