/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <LibCore/AnonymousBuffer.h>
#include <LibGC/CellAllocator.h>
#include <LibJS/Runtime/Realm.h>
#include <LibJS/Runtime/VM.h>
#include <LibTest/TestCase.h>
#include <LibWeb/Bindings/MainThreadVM.h>
#include <LibWeb/Bindings/PrincipalHostDefined.h>
#include <LibWeb/DOM/Document.h>
#include <LibWeb/DOM/ElementFactory.h>
#include <LibWeb/DOM/ShadowRoot.h>
#include <LibWeb/DOM/Text.h>
#include <LibWeb/HTML/HTMLElement.h>
#include <LibWeb/HTML/LocalTraversableNavigable.h>
#include <LibWeb/Namespace.h>
#include <LibWeb/Page/Page.h>
#include <LibWeb/Platform/FontPlugin.h>

// The connected node counts that Nerd Mode reads of a document (NerdMode.md §4.3).

namespace {

class CountingTestPageClient final : public Web::PageClient {
    GC_CELL(CountingTestPageClient, Web::PageClient);
    GC_DECLARE_ALLOCATOR(CountingTestPageClient);

public:
    CountingTestPageClient()
        : m_palette(Gfx::PaletteImpl::create_with_anonymous_buffer(MUST(Core::AnonymousBuffer::create_with_size(sizeof(Gfx::SystemTheme)))))
    {
    }

    virtual Web::PageId id() const override { return Web::PageId { 1 }; }
    virtual Web::Page& page() override { return *m_page; }
    virtual Web::Page const& page() const override { return *m_page; }
    virtual bool is_connection_open() const override { return true; }
    virtual Gfx::Palette palette() const override { return m_palette; }
    virtual Web::DevicePixelRect screen_rect() const override { return {}; }
    virtual double zoom_level() const override { return 1; }
    virtual double device_pixel_ratio() const override { return 1; }
    virtual double device_pixels_per_css_pixel() const override { return 1; }
    virtual Web::CSS::PreferredColorScheme preferred_color_scheme() const override { return Web::CSS::PreferredColorScheme::Auto; }
    virtual Web::CSS::PreferredContrast preferred_contrast() const override { return Web::CSS::PreferredContrast::Auto; }
    virtual Web::CSS::PreferredMotion preferred_motion() const override { return Web::CSS::PreferredMotion::NoPreference; }
    virtual size_t screen_count() const override { return 1; }
    virtual Queue<Web::QueuedInputEvent>& input_event_queue() override { VERIFY_NOT_REACHED(); }
    virtual void report_finished_handling_input_event(Web::PageId, u64, Web::EventResult) override { }
    virtual Web::HTML::CrossProcessId allocate_cross_process_id() override { return { 1, m_next_cross_process_id++ }; }
    virtual void request_frame() override { }
    virtual void request_file(Web::FileRequest) override { }
    virtual bool is_headless() const override { return true; }
    virtual void visit_edges(Visitor& visitor) override
    {
        Base::visit_edges(visitor);
        visitor.visit(m_page);
    }

    Gfx::Palette m_palette;
    GC::Ptr<Web::Page> m_page;
    u64 m_next_cross_process_id { 1 };
};

GC_DEFINE_ALLOCATOR(CountingTestPageClient);

void install_font_plugin()
{
    static bool installed = [] {
        static Web::Platform::FontPlugin font_plugin(false);
        Web::Platform::FontPlugin::install(font_plugin);
        return true;
    }();
    VERIFY(installed);
}

GC::Ref<Web::DOM::Document> create_document_with_body()
{
    install_font_plugin();
    auto principal_realm = Web::Bindings::create_a_principal_javascript_realm();
    VERIFY(principal_realm.ptr());
    auto& vm = Web::Bindings::main_thread_vm();
    auto client = vm.heap().allocate<CountingTestPageClient>();
    auto page = Web::Page::create(client);
    client->m_page = page.ptr();
    auto traversable = Web::HTML::LocalTraversableNavigable::create_a_new_top_level_traversable(page, nullptr, {});
    page->set_top_level_traversable(traversable);
    GC::Ref document = *traversable->active_document();
    if (!document->body())
        MUST(document->populate_with_html_head_and_body());
    return document;
}

GC::Ref<Web::DOM::Element> create_div(Web::DOM::Document& document)
{
    return MUST(Web::DOM::create_element(document, "div"_utf16_fly_string, Web::Namespace::HTML));
}

// What a full walk of the document counts, for comparison.
Web::DOM::Document::ConnectedNodeCounts walked_counts(Web::DOM::Document& document)
{
    Web::DOM::Document::ConnectedNodeCounts counts;
    document.for_each_shadow_including_inclusive_descendant([&](Web::DOM::Node& node) {
        ++counts.nodes;
        if (node.is_element())
            ++counts.elements;
        return Web::TraversalDecision::Continue;
    });
    return counts;
}

constexpr size_t unlimited_walk = NumericLimits<size_t>::max();

void expect_counts(Web::DOM::Document& document)
{
    auto counts = document.connected_node_counts(unlimited_walk);
    auto expected = walked_counts(document);
    EXPECT(!counts.is_partial);
    EXPECT_EQ(counts.nodes, expected.nodes);
    EXPECT_EQ(counts.elements, expected.elements);
}

}

TEST_CASE(a_document_counts_nothing_until_asked)
{
    auto document = create_document_with_body();
    EXPECT(!document->counts_connected_nodes());
    MUST(document->body()->append_child(create_div(document)));
    EXPECT(!document->counts_connected_nodes());

    document->start_counting_connected_nodes();
    EXPECT(document->counts_connected_nodes());
    expect_counts(document);

    document->stop_counting_connected_nodes();
    EXPECT(!document->counts_connected_nodes());
}

TEST_CASE(insertions_and_removals_move_the_counts)
{
    auto document = create_document_with_body();
    document->start_counting_connected_nodes();
    auto before = document->connected_node_counts(unlimited_walk);
    EXPECT(!before.is_partial);

    auto parent = create_div(document);
    MUST(parent->append_child(create_div(document)));
    MUST(parent->append_child(document->create_text_node("text"_utf16)));
    // A subtree that is not connected counts for nothing.
    EXPECT_EQ(document->connected_node_counts(unlimited_walk).nodes, before.nodes);

    MUST(document->body()->append_child(parent));
    auto inserted = document->connected_node_counts(unlimited_walk);
    EXPECT_EQ(inserted.nodes, before.nodes + 3);
    EXPECT_EQ(inserted.elements, before.elements + 2);
    expect_counts(document);

    parent->remove();
    auto removed = document->connected_node_counts(unlimited_walk);
    EXPECT_EQ(removed.nodes, before.nodes);
    EXPECT_EQ(removed.elements, before.elements);
    expect_counts(document);
}

TEST_CASE(shadow_trees_are_counted)
{
    auto document = create_document_with_body();
    auto host = create_div(document);
    MUST(document->body()->append_child(host));
    document->start_counting_connected_nodes();
    auto before = document->connected_node_counts(unlimited_walk);

    auto shadow_root = MUST(host->attach_shadow({ .mode = Web::Bindings::ShadowRootMode::Open }));
    MUST(shadow_root->append_child(create_div(document)));
    auto attached = document->connected_node_counts(unlimited_walk);
    // The shadow root and the element in it.
    EXPECT_EQ(attached.nodes, before.nodes + 2);
    EXPECT_EQ(attached.elements, before.elements + 1);
    expect_counts(document);

    // The host leaves with its shadow tree.
    host->remove();
    EXPECT_EQ(document->connected_node_counts(unlimited_walk).nodes, before.nodes - 1);
    expect_counts(document);

    // The walk of a document counted only now covers the shadow tree too.
    MUST(document->body()->append_child(host));
    document->stop_counting_connected_nodes();
    document->start_counting_connected_nodes();
    expect_counts(document);
}

TEST_CASE(a_connected_move_changes_no_count)
{
    auto document = create_document_with_body();
    auto first = create_div(document);
    auto second = create_div(document);
    MUST(document->body()->append_child(first));
    MUST(document->body()->append_child(second));
    MUST(first->append_child(create_div(document)));
    document->start_counting_connected_nodes();
    auto before = document->connected_node_counts(unlimited_walk);

    MUST(second->move_before(*first->first_child(), nullptr));
    auto after = document->connected_node_counts(unlimited_walk);
    EXPECT_EQ(after.nodes, before.nodes);
    EXPECT_EQ(after.elements, before.elements);
    expect_counts(document);
}

TEST_CASE(a_node_adopted_from_another_document_moves_between_their_counts)
{
    auto document = create_document_with_body();
    auto other_document = create_document_with_body();
    auto moving = create_div(other_document);
    MUST(moving->append_child(create_div(other_document)));
    MUST(other_document->body()->append_child(moving));

    document->start_counting_connected_nodes();
    other_document->start_counting_connected_nodes();
    auto before = document->connected_node_counts(unlimited_walk);
    auto other_before = other_document->connected_node_counts(unlimited_walk);

    // Inserting it here adopts it, which takes it out of the other document first.
    MUST(document->body()->append_child(moving));
    EXPECT_EQ(&moving->document(), document.ptr());
    EXPECT_EQ(document->connected_node_counts(unlimited_walk).nodes, before.nodes + 2);
    EXPECT_EQ(other_document->connected_node_counts(unlimited_walk).nodes, other_before.nodes - 2);
    expect_counts(document);
    expect_counts(other_document);
}

TEST_CASE(the_walk_of_a_loaded_document_is_bounded_and_partial_until_done)
{
    auto document = create_document_with_body();
    for (int i = 0; i < 8; ++i)
        MUST(document->body()->append_child(create_div(document)));
    auto expected = walked_counts(document);

    document->start_counting_connected_nodes();
    auto first = document->connected_node_counts(3);
    EXPECT(first.is_partial);
    EXPECT_EQ(first.nodes, 3u);

    // A change to the tree before the walk is done starts it over, so nothing is counted twice or missed. The call
    // that finds its walk started over walks twice its budget.
    MUST(document->body()->append_child(create_div(document)));
    ++expected.nodes;
    ++expected.elements;
    auto restarted = document->connected_node_counts(1, unlimited_walk);
    EXPECT(restarted.is_partial);
    EXPECT_EQ(restarted.nodes, 2u);

    // A move starts it over as well, and the budget doubles again. Further changes before the next call lose nothing
    // more, so they do not double it again.
    MUST(document->body()->move_before(*document->body()->last_child(), document->body()->first_child()));
    MUST(document->body()->move_before(*document->body()->last_child(), document->body()->first_child()));
    EXPECT_EQ(document->connected_node_counts(1, unlimited_walk).nodes, 4u);

    // A walk that goes on undisturbed keeps the budget it has.
    auto continued = document->connected_node_counts(1, unlimited_walk);
    EXPECT(continued.is_partial);
    EXPECT_EQ(continued.nodes, 8u);

    Web::DOM::Document::ConnectedNodeCounts counts;
    do {
        counts = document->connected_node_counts(4);
    } while (counts.is_partial);
    EXPECT_EQ(counts.nodes, expected.nodes);
    EXPECT_EQ(counts.elements, expected.elements);
}

TEST_CASE(the_walk_ends_even_if_the_tree_changes_between_every_two_calls)
{
    auto document = create_document_with_body();
    for (int i = 0; i < 200; ++i)
        MUST(document->body()->append_child(create_div(document)));
    document->start_counting_connected_nodes();

    // A page that changes a node more often than it is sampled, as a clock does, before every call.
    auto clock = document->create_text_node("0"_utf16);
    MUST(document->body()->append_child(clock));
    Web::DOM::Document::ConnectedNodeCounts counts;
    size_t calls = 0;
    do {
        clock->remove();
        MUST(document->body()->append_child(clock));
        counts = document->connected_node_counts(4, 1024);
        ++calls;
    } while (counts.is_partial && calls < 100);

    // 4, 8, ..., 256 nodes: the budget passes the document's ~205 nodes on the seventh call.
    EXPECT(!counts.is_partial);
    EXPECT(calls <= 7u);
    auto expected = walked_counts(document);
    EXPECT_EQ(counts.nodes, expected.nodes);
    EXPECT_EQ(counts.elements, expected.elements);

    // Once done, the changes move the counts by themselves.
    clock->remove();
    EXPECT_EQ(document->connected_node_counts(0).nodes, expected.nodes - 1);
    MUST(document->body()->append_child(clock));
    expect_counts(document);
}

TEST_CASE(no_call_walks_more_than_its_maximum)
{
    auto document = create_document_with_body();
    for (int i = 0; i < 200; ++i)
        MUST(document->body()->append_child(create_div(document)));
    document->start_counting_connected_nodes();

    // A tree that changes before every call, and is larger than the most any call may walk, is never walked to the end:
    // each sample stays bounded, and says it is partial.
    auto clock = document->create_text_node("0"_utf16);
    MUST(document->body()->append_child(clock));
    for (size_t calls = 0; calls < 20; ++calls) {
        clock->remove();
        MUST(document->body()->append_child(clock));
        auto counts = document->connected_node_counts(4, 64);
        EXPECT(counts.is_partial);
        EXPECT(counts.nodes <= 64u);
    }

    // Once the tree stops changing, the walk goes on at the maximum and ends.
    Web::DOM::Document::ConnectedNodeCounts counts;
    size_t calls = 0;
    do {
        counts = document->connected_node_counts(4, 64);
        ++calls;
    } while (counts.is_partial && calls < 100);
    EXPECT(!counts.is_partial);
    EXPECT(calls <= 4u);
    expect_counts(document);
}

TEST_CASE(counting_stops_with_the_counter)
{
    auto document = create_document_with_body();
    document->start_counting_connected_nodes();
    (void)document->connected_node_counts(unlimited_walk);
    document->stop_counting_connected_nodes();

    // Nodes that come and go while nothing counts are found by the walk of the next count.
    MUST(document->body()->append_child(create_div(document)));
    document->start_counting_connected_nodes();
    EXPECT(document->connected_node_counts(0).is_partial);
    expect_counts(document);
}
