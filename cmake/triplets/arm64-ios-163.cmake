# vcpkg's arm64-ios, built for iOS 16.3, the lowest iOS we support (vcpkg's own triplet leaves the
# minimum at the SDK's default, so its libraries would require a newer iOS than ours do).
set(VCPKG_TARGET_ARCHITECTURE arm64)
set(VCPKG_CRT_LINKAGE dynamic)
set(VCPKG_LIBRARY_LINKAGE static)
set(VCPKG_CMAKE_SYSTEM_NAME iOS)
set(VCPKG_OSX_SYSROOT iphoneos)
set(VCPKG_OSX_DEPLOYMENT_TARGET 16.3)
