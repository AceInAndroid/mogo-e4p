// 以同一数据集对照索引与低内存后备路径。/ Compare indexed and low-memory lookups on identical records.
static void check_lookup_cost(uint32_t count) {
    book_shelf_cache_t c = {.count = count};
    c.records = calloc(count, sizeof(*c.records));
    assert(c.records);
    for (unsigned i = 0; i < count; ++i) {
        snprintf(c.records[i].path, sizeof(c.records[i].path), "books/title-%u.epub", i);
        snprintf(c.records[i].name, sizeof(c.records[i].name), "%u", i);
    }
    unsigned cost[2];
    for (int indexed = 0; indexed <= 1; ++indexed) {
        fail_index = !indexed;
        cache_index_build(&c);
        assert((c.slots != NULL) == indexed);
        visits = 0;
        for (unsigned i = 0; i < count; ++i) {
            char title[20];
            assert(book_shelf_cache_lookup(&c, c.records[i].path, 0, 0, title, sizeof(title), NULL, 0));
            assert(!strcmp(title, c.records[i].name));
        }
        cost[indexed] = visits;
    }
    assert(cost[0] == count * (count + 1) / 2 && cost[1] < 6 * count);
    printf("cache %u: %u -> %u record visits\n", count, cost[0], cost[1]);
    free(c.slots);
    c.slots = NULL;
    strcpy(c.records[1].path, c.records[0].path);
    strcpy(c.records[2].path, c.records[0].path);
    c.records[0].modified = 1;
    cache_index_build(&c);
    char title[20];
    assert(book_shelf_cache_lookup(&c, c.records[0].path, 0, 0, title, sizeof(title), NULL, 0));
    assert(!strcmp(title, "1"));
    assert(!book_shelf_cache_lookup(&c, c.records[0].path, 0, 2, NULL, 0, NULL, 0));
    free(c.slots);
    free(c.records);
}
