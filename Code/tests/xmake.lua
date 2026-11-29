
target("TPTests")
    set_kind("binary")
    set_group("Tests")
    add_includedirs(
        ".", "../encoding")
    add_headerfiles("**.h")
    add_files("*.cpp")
    -- PlaybackClock keeps its methods out of line next to the class, in the client
    -- tree. Nothing else from there is linked into the tests, so the one source is
    -- built here; without it playback_clock.cpp links against declarations only.
    add_files("../client/Systems/PlaybackClock.cpp")
    add_deps("SkyrimEncoding")
    add_packages(
        "tiltedcore",
        "hopscotch-map",
        "catch2",
        "mimalloc",
        "glm")
