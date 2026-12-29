#[derive(Debug, Clone, Copy)]
pub struct Rankings {
    pub rank_by_player: [u8; 4],
}

impl Rankings {
    #[must_use]
    pub fn new(scores: [i32; 4]) -> Self {
        let mut player_by_rank = [0usize, 1, 2, 3];
        player_by_rank.sort_by(|&a, &b| scores[b].cmp(&scores[a]).then_with(|| a.cmp(&b)));

        let mut rank_by_player = [0u8; 4];
        for (rank, &player) in player_by_rank.iter().enumerate() {
            rank_by_player[player] = rank as u8;
        }
        Self { rank_by_player }
    }
}
