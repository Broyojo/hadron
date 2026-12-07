// How many Metal 4 timestamp counter heaps one process may create, and how large (docs/findings.md #105).
// Creates heaps of COUNT entries until Metal refuses one and prints how many it made. On an M4 with
// macOS 27.2.1: 32 of any size up to 4096; 16384 is refused as too large.
// Usage: counter-heap-limit [COUNT]
#import <Metal/Metal.h>
#include <stdio.h>
#include <stdlib.h>
int main(int argc, char **argv) {
   @autoreleasepool {
      NSUInteger n = argc > 1 ? strtoul(argv[1], 0, 0) : 4096;
      id<MTLDevice> dev = MTLCreateSystemDefaultDevice();
      MTL4CounterHeapDescriptor *d = [MTL4CounterHeapDescriptor new];
      d.type = MTL4CounterHeapTypeTimestamp; d.count = n;
      NSMutableArray *heaps = [NSMutableArray array];
      for (int i = 0; i < 100000; i++) {
         NSError *e = nil;
         id<MTL4CounterHeap> h = [dev newCounterHeapWithDescriptor:d error:&e];
         if (!h) { printf("count %lu: heap %d failed: %s\n", (unsigned long)n, i, e.localizedDescription.UTF8String ?: "nil"); break; }
         [heaps addObject:h];
      }
      printf("made %lu heaps of %lu\n", (unsigned long)heaps.count, (unsigned long)n);
   }
}
