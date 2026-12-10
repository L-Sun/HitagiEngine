#include "test_macros.hpp"
#include <cstdio>
import interop.gtest;

import std;
import core;
import test_utils;

using namespace hitagi;

std::filesystem::path create_temp_file(std::string_view name, std::string_view content) {
    std::filesystem::path path = std::filesystem::temp_directory_path() / name;
    path += ".tmp";

    std::fstream file;
    file.open(path, std::ios::out | std::ios::binary);
    EXPECT_TRUE(file.is_open()) << "Can not create temp file for testing!";

    file.write(content.data(), content.size());
    file.close();

    return path;
}

void remove_temp_file(const std::filesystem::path& path) {
    EXPECT_EQ(std::remove(path.string().c_str()), 0) << "Can not delete test temp file!";
}

TEST(FileIoManagerTest, ReadFile) {
    auto content =
        "Hello world!\r\n"
        "Current test is reading test.";

    auto path = create_temp_file("ReadFile", content);

    core::IOService  file_io;
    auto             buffer = file_io.SyncOpenAndReadBinary(path);
    std::pmr::string result(reinterpret_cast<const char*>(buffer.GetData()), buffer.GetDataSize());

    EXPECT_STREQ(content, result.c_str());

    remove_temp_file(path);
}

TEST(FileIoManagerTest, SaveFile) {
    std::pmr::string content = "Hello world!";
    core::Buffer     buffer(content.size(), reinterpret_cast<const std::byte*>(content.data()));
    auto             path = std::filesystem::temp_directory_path() / "SaveFile.tmp";

    core::IOService file_io;
    file_io.SaveBuffer(path, buffer);
    buffer = file_io.SyncOpenAndReadBinary(path);

    EXPECT_STREQ(content.c_str(), std::pmr::string(reinterpret_cast<const char*>(buffer.GetData()), buffer.GetDataSize()).c_str());

    remove_temp_file(path);
}

TEST(FileIoManagerTest, VirtualMountSchemes) {
    core::IOService file_io;
    EXPECT_EQ(file_io.ResolvePath("engine://shaders/core/bindless.slang").generic_string(),
              "hitagi/engine/assets/shaders/core/bindless.slang");
    EXPECT_TRUE(file_io.Exists("engine://shaders/core/bindless.slang"));

    file_io.Mount("game", "examples/usd-viewer/assets");
    EXPECT_EQ(file_io.ResolvePath("game://studio.usda").generic_string(),
              "examples/usd-viewer/assets/studio.usda");
    EXPECT_TRUE(file_io.Exists("game://studio.usda"));

    // Plain filesystem paths (including single-letter Windows drives) pass through untouched.
    EXPECT_EQ(file_io.ResolvePath("tests/fixtures/test.png").generic_string(), "tests/fixtures/test.png");
    EXPECT_EQ(file_io.ResolvePath("C:/Temp/file.bin").generic_string(), "C:/Temp/file.bin");

    EXPECT_THROW((void)file_io.ResolvePath("unknown://foo.bin"), std::invalid_argument);
    file_io.Unmount("game");
    EXPECT_THROW((void)file_io.ResolvePath("game://studio.usda"), std::invalid_argument);
}
