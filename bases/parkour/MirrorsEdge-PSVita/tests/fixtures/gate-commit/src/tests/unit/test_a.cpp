TEST(data) {
}
TEST(open_case) {
}
#ifdef ZLIB
TEST(zlib) {
}
#else
TEST(without_zlib) {
}
#endif
TEST(other) {
    getenv("OTHER_DATA");
}
