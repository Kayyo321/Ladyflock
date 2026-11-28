/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <LibCore/EventLoop.h>
#include <LibGC/Cell.h>
#include <LibGC/CellAllocator.h>
#include <LibGC/DeferGC.h>
#include <LibGC/Heap.h>
#include <LibGC/Root.h>
#include <LibTest/TestCase.h>

namespace {

class TelemetryCell final : public GC::Cell {
    GC_CELL(TelemetryCell, GC::Cell);
    GC_DECLARE_ALLOCATOR(TelemetryCell);

private:
    TelemetryCell() = default;

    [[maybe_unused]] FlatPtr m_payload[4] {};
};

GC_DEFINE_ALLOCATOR(TelemetryCell);

}

TEST_CASE(a_new_heap_reports_no_collection)
{
    Core::EventLoop event_loop;
    GC::Heap heap([](auto&) { }, GC::Heap::BecomeThreadDefault::No);

    auto telemetry = heap.telemetry();
    EXPECT_EQ(telemetry.collections, 0u);
    EXPECT_EQ(telemetry.last_collection_pause, AK::Duration::zero());
    EXPECT(!telemetry.allocation_bytes_per_second_since_last_collection.has_value());
}

TEST_CASE(each_collection_is_counted_and_the_marked_bytes_describe_it)
{
    Core::EventLoop event_loop;
    GC::Heap heap([](auto&) { }, GC::Heap::BecomeThreadDefault::No);

    GC::Root<TelemetryCell> kept { heap.allocate<TelemetryCell>() };
    auto before = heap.telemetry();
    EXPECT(before.total_allocated_bytes >= sizeof(TelemetryCell));
    EXPECT(before.allocated_bytes_since_last_collection >= sizeof(TelemetryCell));

    heap.collect_garbage();
    auto after_one = heap.telemetry();
    EXPECT_EQ(after_one.collections, before.collections + 1);
    EXPECT(after_one.marked_cell_bytes >= sizeof(TelemetryCell));
    EXPECT_EQ(after_one.allocated_bytes_since_last_collection, 0u);
    EXPECT(after_one.last_collection_pause >= AK::Duration::zero());

    heap.collect_garbage();
    EXPECT_EQ(heap.telemetry().collections, before.collections + 2);

    // The total only grows, and what is allocated after a collection counts towards the rate since it.
    (void)heap.allocate<TelemetryCell>();
    auto after_allocation = heap.telemetry();
    EXPECT(after_allocation.total_allocated_bytes > after_one.total_allocated_bytes);
    EXPECT(after_allocation.allocated_bytes_since_last_collection >= sizeof(TelemetryCell));
}

TEST_CASE(a_deferred_collection_counts_once_it_runs)
{
    Core::EventLoop event_loop;
    GC::Heap heap([](auto&) { }, GC::Heap::BecomeThreadDefault::No);

    auto before = heap.telemetry().collections;
    {
        GC::DeferGC defer_gc { heap };
        heap.collect_garbage();
        EXPECT_EQ(heap.telemetry().collections, before);
    }
    EXPECT_EQ(heap.telemetry().collections, before + 1);
}
