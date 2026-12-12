#include "hashmap.h"
#include "test.h"

int test_status = 0;

HASHMAP_DECLARE_DEFINE(int, map) // NOLINT(clang-analyzer-core.NullDereference)

void dummy(int *unused) {}
int copy_fn(int v) { return v; }

static int first_destroyed, second_destroyed;

static void destroy_first(int *unused) {
    (void)unused;
    ++first_destroyed;
}

static void destroy_second(int *unused) {
    (void)unused;
    ++second_destroyed;
}

int main(void) {
    map_t hm;
    map_init(&hm, dummy, copy_fn);

    // Storage is allocated on the first insert, so an empty map must answer
    // lookups and removals without reaching into a bucket array.
    TEST(hm.buckets == NULL, "No buckets before the first insert");
    TEST(map_get(&hm, "x") == NULL, "Lookup in an empty map");
    TEST(map_remove(&hm, "x") == 0, "Removal from an empty map");

    map_insert(&hm, "x", 12);
    TEST(hm.buckets != NULL, "Buckets after the first insert");
    TEST(*map_get(&hm, "x") == 12, "Access by key");
    TEST(hm.size == 1, "Size after inserting");

    map_insert(&hm, "y", 13);
    TEST(*map_get(&hm, "y") == 13, "Access by key");
    TEST(hm.size == 2, "Size after inserting");

    map_insert(&hm, "x", 42);
    TEST(*map_get(&hm, "x") == 42, "Rewriting by key");
    TEST(hm.size == 2, "Size after rewriting");

    TEST(map_get(&hm, "unknown") == NULL, "Unknown key");
    char keys[100][16];

    for (int i = 0; i < 100; ++i) {
        sprintf(keys[i], "key%d", i);
        map_insert(&hm, keys[i], i);
    }

    for (int i = 0; i < 100; ++i) {
        TEST(*map_get(&hm, keys[i]) == i, "Access after rehash");
    }

    map_destroy(&hm);

    TEST(hm.size == 0, "Size after destroy");
    TEST(hm.buckets == NULL, "Buckets after destroy");
    TEST(hm.buckets_count == 0, "Buckets count after destroy");

    map_t first, second;
    map_init(&first, destroy_first, copy_fn);
    map_insert(&first, "first", 1);
    map_init(&second, destroy_second, copy_fn);
    map_insert(&second, "second", 2);
    map_destroy(&first);
    TEST(first_destroyed == 1 && second_destroyed == 0, "Destroy callback belongs to its map");
    map_destroy(&second);
    TEST(first_destroyed == 1 && second_destroyed == 1, "Each map destroys its own values");

    return test_status;
}
