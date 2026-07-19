namespace fixture {

#define TWO_DECLARATION_PREFIX                                                 \
    int unrelated;                                                             \
    int
TWO_DECLARATION_PREFIX unexpectedlyUnrepresentable() { return 0; }

} // namespace fixture
