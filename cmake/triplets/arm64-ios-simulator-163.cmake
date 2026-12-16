# vcpkg's arm64-ios-simulator, built for iOS 16.3 (see arm64-ios-163.cmake). Used without the tls
# feature: the openssl port of our vcpkg baseline configures every arm64 iOS build as ios64-xcrun,
# i.e. for devices, and device objects do not link into a simulator binary.
set(VCPKG_TARGET_ARCHITECTURE arm64)
set(VCPKG_CRT_LINKAGE dynamic)
set(VCPKG_LIBRARY_LINKAGE static)
set(VCPKG_CMAKE_SYSTEM_NAME iOS)
set(VCPKG_OSX_SYSROOT iphonesimulator)
set(VCPKG_OSX_DEPLOYMENT_TARGET 16.3)
