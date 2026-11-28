/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

//! Nerd Mode's summary of the frames a context presents. A context collects it only while the browser asks for it, and
//! then keeps a fixed amount of state: no frame allocates, and the summary is worked out only when it is sent.

use libcompositing_rust::ipc_types::Compositing_CompositorFrameStats as CompositorFrameStats;
use libcompositing_rust::time::{Duration, MonotonicTime};

/// The browser hears of a context's frames at most this often.
pub const SHORTEST_TIME_BETWEEN_PUBLISHED_FRAME_STATS: Duration = Duration::from_milliseconds(500);

/// The frames whose times the 95th percentile is taken over: two seconds at 60 Hz, one at 120 Hz.
pub const RECENT_FRAME_TIME_COUNT: usize = 120;

/// What painting a frame found of it, noted before the frame is presented.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct PaintedFrameSummary {
    pub layer_count: u32,
    pub tiles_rastered: u64,
    pub window_server_shows_high_dynamic_range: bool,
}

/// What the compositor knows of how a frame reached the screen, besides what painting it found.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct PresentedFrameDetails {
    pub frame_time: Duration,
    pub rastered_on_gpu: bool,
}

/// What a context reports of how its frames reach the screen as it sends the summary.
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct PresentationDetails {
    pub shown_in_remote_layer: bool,
    pub display_refresh_rate: Option<f64>,
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub enum FrameStatsPublication {
    /// Nothing changed since the summary was last sent, or a timer to send it is already set.
    Nothing,
    Now(CompositorFrameStats),
    /// The summary was sent too short a time ago, so it goes out this much later.
    After(Duration),
}

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
struct LatestFrame {
    summary: PaintedFrameSummary,
    details: PresentedFrameDetails,
}

/// One collection of a context's frame statistics, which the browser knows by its id.
#[derive(Clone, Debug)]
pub struct FrameStatsCollection {
    collection_id: u64,
    painted_frame: Option<PaintedFrameSummary>,
    latest_frame: Option<LatestFrame>,
    tiles_rastered_total: u64,
    // A ring of the times of the last frames presented, in microseconds.
    recent_frame_times: [u32; RECENT_FRAME_TIME_COUNT],
    recent_frame_time_count: usize,
    next_recent_frame_time_index: usize,
    has_unpublished_frames: bool,
    published_at: Option<MonotonicTime>,
    publication_is_scheduled: bool,
}

fn saturating_u32(value: u64) -> u32 {
    u32::try_from(value).unwrap_or(u32::MAX)
}

fn microseconds_of(duration: Duration) -> u32 {
    saturating_u32(u64::try_from(duration.nanoseconds() / 1000).unwrap_or(0))
}

/// The nearest-rank 95th percentile of the times, which it reorders.
fn ninety_fifth_percentile_of(times: &mut [u32]) -> u32 {
    if times.is_empty() {
        return 0;
    }
    let rank = (times.len() * 95).div_ceil(100).max(1);
    let (_, value, _) = times.select_nth_unstable(rank - 1);
    *value
}

fn millihertz_of(refresh_rate: f64) -> Option<u32> {
    if !refresh_rate.is_finite() || refresh_rate <= 0.0 {
        return None;
    }
    let millihertz = (refresh_rate * 1000.0).round();
    (millihertz <= f64::from(u32::MAX)).then_some(millihertz as u32)
}

impl FrameStatsCollection {
    pub fn new(collection_id: u64) -> Self {
        Self {
            collection_id,
            painted_frame: None,
            latest_frame: None,
            tiles_rastered_total: 0,
            recent_frame_times: [0; RECENT_FRAME_TIME_COUNT],
            recent_frame_time_count: 0,
            next_recent_frame_time_index: 0,
            has_unpublished_frames: false,
            published_at: None,
            publication_is_scheduled: false,
        }
    }

    pub fn collection_id(&self) -> u64 {
        self.collection_id
    }

    /// Takes in what painting the frame about to be presented found. A later paint before the frame is presented
    /// replaces it, and its tiles are counted with those of the frame.
    pub fn note_painted_frame(&mut self, summary: PaintedFrameSummary) {
        self.painted_frame = Some(match self.painted_frame {
            Some(earlier) => PaintedFrameSummary {
                tiles_rastered: earlier.tiles_rastered.saturating_add(summary.tiles_rastered),
                ..summary
            },
            None => summary,
        });
    }

    /// Takes in that a frame was presented. A frame that painted nothing new shows the layers of the frame before.
    pub fn did_present_frame(&mut self, details: PresentedFrameDetails) {
        let summary = self.painted_frame.take().unwrap_or_else(|| PaintedFrameSummary {
            tiles_rastered: 0,
            ..self
                .latest_frame
                .map(|latest_frame| latest_frame.summary)
                .unwrap_or_default()
        });
        self.tiles_rastered_total = self.tiles_rastered_total.saturating_add(summary.tiles_rastered);
        self.recent_frame_times[self.next_recent_frame_time_index] = microseconds_of(details.frame_time);
        self.next_recent_frame_time_index = (self.next_recent_frame_time_index + 1) % RECENT_FRAME_TIME_COUNT;
        self.recent_frame_time_count = (self.recent_frame_time_count + 1).min(RECENT_FRAME_TIME_COUNT);
        self.latest_frame = Some(LatestFrame { summary, details });
        self.has_unpublished_frames = true;
    }

    /// The summary to send now, if a frame was presented since it was last sent and that was long enough ago. A timer
    /// the caller set on an earlier answer of `After` and that fired calls `publication_timer_fired` first.
    pub fn take_stats_to_publish(
        &mut self,
        now: MonotonicTime,
        presentation: PresentationDetails,
    ) -> FrameStatsPublication {
        if !self.has_unpublished_frames {
            return FrameStatsPublication::Nothing;
        }
        let Some(latest_frame) = self.latest_frame else {
            return FrameStatsPublication::Nothing;
        };
        if let Some(published_at) = self.published_at {
            let earliest_next_publication = published_at + SHORTEST_TIME_BETWEEN_PUBLISHED_FRAME_STATS;
            if now < earliest_next_publication {
                if std::mem::replace(&mut self.publication_is_scheduled, true) {
                    return FrameStatsPublication::Nothing;
                }
                return FrameStatsPublication::After(earliest_next_publication - now);
            }
        }
        self.published_at = Some(now);
        self.has_unpublished_frames = false;
        self.publication_is_scheduled = false;

        let mut recent_frame_times = self.recent_frame_times;
        let p95_frame_time_microseconds =
            ninety_fifth_percentile_of(&mut recent_frame_times[..self.recent_frame_time_count]);
        FrameStatsPublication::Now(CompositorFrameStats {
            layer_count: latest_frame.summary.layer_count,
            tiles_rastered_last_frame: saturating_u32(latest_frame.summary.tiles_rastered),
            tiles_rastered_total: self.tiles_rastered_total,
            last_frame_time_microseconds: microseconds_of(latest_frame.details.frame_time),
            p95_frame_time_microseconds,
            uses_gpu_rasterization: latest_frame.details.rastered_on_gpu,
            uses_remote_layer: presentation.shown_in_remote_layer,
            hdr_active: latest_frame.summary.window_server_shows_high_dynamic_range,
            display_refresh_rate_millihertz: presentation.display_refresh_rate.and_then(millihertz_of),
        })
    }

    pub fn publication_timer_fired(&mut self) {
        self.publication_is_scheduled = false;
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn at_milliseconds(milliseconds: i64) -> MonotonicTime {
        MonotonicTime::from_nanoseconds(milliseconds * 1_000_000)
    }

    fn frame_of(microseconds: i64) -> PresentedFrameDetails {
        PresentedFrameDetails {
            frame_time: Duration::from_nanoseconds(microseconds * 1000),
            rastered_on_gpu: true,
        }
    }

    fn published(publication: FrameStatsPublication) -> CompositorFrameStats {
        match publication {
            FrameStatsPublication::Now(stats) => stats,
            other => panic!("expected stats to publish, got {other:?}"),
        }
    }

    #[test]
    fn nothing_is_published_before_a_frame_is_presented() {
        let mut collection = FrameStatsCollection::new(1);
        collection.note_painted_frame(PaintedFrameSummary {
            layer_count: 3,
            tiles_rastered: 4,
            window_server_shows_high_dynamic_range: false,
        });
        assert_eq!(
            collection.take_stats_to_publish(at_milliseconds(0), PresentationDetails::default()),
            FrameStatsPublication::Nothing
        );
    }

    #[test]
    fn the_summary_describes_the_frame_presented_last_and_counts_every_tile() {
        let mut collection = FrameStatsCollection::new(7);
        collection.note_painted_frame(PaintedFrameSummary {
            layer_count: 2,
            tiles_rastered: 10,
            window_server_shows_high_dynamic_range: false,
        });
        collection.did_present_frame(frame_of(4000));
        collection.note_painted_frame(PaintedFrameSummary {
            layer_count: 5,
            tiles_rastered: 3,
            window_server_shows_high_dynamic_range: true,
        });
        collection.did_present_frame(frame_of(2500));
        let stats = published(collection.take_stats_to_publish(
            at_milliseconds(0),
            PresentationDetails {
                shown_in_remote_layer: true,
                display_refresh_rate: Some(119.88),
            },
        ));
        assert_eq!(collection.collection_id(), 7);
        assert_eq!(stats.layer_count, 5);
        assert_eq!(stats.tiles_rastered_last_frame, 3);
        assert_eq!(stats.tiles_rastered_total, 13);
        assert_eq!(stats.last_frame_time_microseconds, 2500);
        assert!(stats.uses_gpu_rasterization);
        assert!(stats.uses_remote_layer);
        assert!(stats.hdr_active);
        assert_eq!(stats.display_refresh_rate_millihertz, Some(119_880));
    }

    #[test]
    fn an_unknown_refresh_rate_stays_unknown() {
        let mut collection = FrameStatsCollection::new(1);
        collection.did_present_frame(frame_of(1000));
        let stats = published(collection.take_stats_to_publish(at_milliseconds(0), PresentationDetails::default()));
        assert_eq!(stats.display_refresh_rate_millihertz, None);
    }

    #[test]
    fn a_frame_that_painted_nothing_new_shows_the_layers_of_the_frame_before() {
        let mut collection = FrameStatsCollection::new(1);
        collection.note_painted_frame(PaintedFrameSummary {
            layer_count: 4,
            tiles_rastered: 6,
            window_server_shows_high_dynamic_range: false,
        });
        collection.did_present_frame(frame_of(1000));
        collection.did_present_frame(frame_of(1000));
        let stats = published(collection.take_stats_to_publish(at_milliseconds(0), PresentationDetails::default()));
        assert_eq!(stats.layer_count, 4);
        assert_eq!(stats.tiles_rastered_last_frame, 0);
        assert_eq!(stats.tiles_rastered_total, 6);
    }

    #[test]
    fn publications_are_at_least_half_a_second_apart_and_one_timer_covers_them() {
        let mut collection = FrameStatsCollection::new(1);
        collection.did_present_frame(frame_of(1000));
        published(collection.take_stats_to_publish(at_milliseconds(1000), PresentationDetails::default()));

        assert_eq!(
            collection.take_stats_to_publish(at_milliseconds(1100), PresentationDetails::default()),
            FrameStatsPublication::Nothing,
            "nothing new was presented"
        );

        collection.did_present_frame(frame_of(1000));
        assert_eq!(
            collection.take_stats_to_publish(at_milliseconds(1200), PresentationDetails::default()),
            FrameStatsPublication::After(Duration::from_milliseconds(300))
        );
        collection.did_present_frame(frame_of(1000));
        assert_eq!(
            collection.take_stats_to_publish(at_milliseconds(1300), PresentationDetails::default()),
            FrameStatsPublication::Nothing,
            "the timer set for the earlier frame sends this one too"
        );

        collection.publication_timer_fired();
        published(collection.take_stats_to_publish(at_milliseconds(1500), PresentationDetails::default()));
        assert_eq!(
            collection.take_stats_to_publish(at_milliseconds(2500), PresentationDetails::default()),
            FrameStatsPublication::Nothing
        );
    }

    #[test]
    fn the_95th_percentile_is_of_the_most_recent_frames_only() {
        let mut collection = FrameStatsCollection::new(1);
        // Slow frames that the ring forgets once enough fast ones follow.
        for _ in 0..RECENT_FRAME_TIME_COUNT {
            collection.did_present_frame(frame_of(50_000));
        }
        for _ in 0..RECENT_FRAME_TIME_COUNT {
            collection.did_present_frame(frame_of(2000));
        }
        let stats = published(collection.take_stats_to_publish(at_milliseconds(0), PresentationDetails::default()));
        assert_eq!(stats.p95_frame_time_microseconds, 2000);

        // 6 slow frames of the last 120 lie above the 95th percentile's rank of 114, so it stays at the fast frames.
        for _ in 0..6 {
            collection.did_present_frame(frame_of(30_000));
        }
        let stats = published(collection.take_stats_to_publish(at_milliseconds(1000), PresentationDetails::default()));
        assert_eq!(stats.p95_frame_time_microseconds, 2000);
        assert_eq!(stats.last_frame_time_microseconds, 30_000);

        collection.did_present_frame(frame_of(30_000));
        let stats = published(collection.take_stats_to_publish(at_milliseconds(2000), PresentationDetails::default()));
        assert_eq!(stats.p95_frame_time_microseconds, 30_000);
    }

    #[test]
    fn the_percentile_of_few_frames_is_their_slowest_near_the_top() {
        assert_eq!(ninety_fifth_percentile_of(&mut []), 0);
        assert_eq!(ninety_fifth_percentile_of(&mut [7]), 7);
        assert_eq!(ninety_fifth_percentile_of(&mut [9, 1, 5]), 9);
        let mut twenty: Vec<u32> = (1..=20).collect();
        assert_eq!(ninety_fifth_percentile_of(&mut twenty), 19);
    }
}
