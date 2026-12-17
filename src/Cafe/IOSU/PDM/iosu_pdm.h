#pragma once
#include "Cafe/IOSU/iosu_types_common.h"

namespace iosu
{
	namespace pdm
	{
		inline constexpr size_t NUM_PLAY_STATS_ENTRIES = 256;
		inline constexpr size_t NUM_PLAY_DIARY_ENTRIES_MAX = 18250; // 0x474A

		struct PlayDiaryEntry
		{
			uint64be titleId;
			uint32be ukn08; // probably minutes
			uint16be dayIndex;
			uint16be ukn0E;
		};

		uint32 GetDiaryEntries(uint8 accountSlot, PlayDiaryEntry* diaryEntries, uint32 maxEntries);

		/* Helper for UI game list */
		struct GameListStat
		{
			struct LastPlayDate
			{
				uint32 year; // if 0 -> never played
				uint32 month;
				uint32 day;

				bool operator<(const LastPlayDate& b) const;
				bool operator==(const LastPlayDate& b) const;
				std::weak_ordering operator<=>(const LastPlayDate& b) const;
			}last_played;
			uint32 numMinutesPlayed;
			uint32 numMinutesActive; // only minutes with controller input (Cemu-only)
		};

		bool GetStatForGamelist(uint64 titleId, GameListStat& stat);

		// active play time of the running title (lock-free, for the overlay), updated every 15 seconds
		void GetActivePlayTimeForOverlay(uint32& totalMinutes, uint32& sessionMinutes);

		IOSUModule* GetModule();
	};
};