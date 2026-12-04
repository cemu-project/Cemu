#pragma once

// staged lookup table suited for cases where the lookup index range can be very large (e.g. memory addresses)
// performs 3 consecutive table lookups, where each table's width is defined by TBitsN
// empty subtables consume no memory beyond the initial two default tables for TBitsY and TBitsZ
template<int TBitsX, int TBitsY, int TBitsZ, typename T>
class LookupTableL3
{
	static_assert(TBitsY <= 8 && TBitsZ <= 8, "Implementation can only handle up to 8 bit per lookup");
	static_assert(std::is_pointer_v<T>);

	struct TableZ // z lookup
	{
		T arr[1 << TBitsZ]{};
	};

	struct TableY // y lookup
	{
		TableZ* arr[1 << TBitsY];
	};

	struct TableZOccupancy
	{
		uint8 counter[1 << TBitsY]{}; // biased by -1
	};

	// by generating placeholder tables we can avoid conditionals in the lookup code since no null-pointer checking is necessary
	TableY* m_placeholderTableY{};
	TableZ* m_placeholderTableZ{};


public:
	LookupTableL3()
	{
		// init placeholder table Z
		m_placeholderTableZ = GenerateNewTableZ();
		// init placeholder table Y (all entries point to placeholder table Z)
		m_placeholderTableY = GenerateNewTableY();
		// init x table
		for (auto& itr : m_tableXArr)
			itr = m_placeholderTableY;
	}

	~LookupTableL3()
	{
		for (uint32 x = 0; x < (1u << TBitsX); ++x)
		{
			if (m_tableXArr[x] != m_placeholderTableY)
			{
				TableY* tableY = m_tableXArr[x];
				for (uint32 y = 0; y < (1u << TBitsY); ++y)
				{
					if (tableY->arr[y] != m_placeholderTableZ)
						delete tableY->arr[y];
				}
				delete tableY;
				delete m_tableZOccupancyArr[x];
			}
		}
		delete m_placeholderTableY;
		delete m_placeholderTableZ;
	}

	// lookup
	// only the bottom most N bits bits are used of the offset
	// N = TBitsX + TBitsY + TBitsZ
	// if no match is found a default-constructed object is returned
	T lookup(uint32 offset)
	{
		uint32 indexX = (offset >> (TBitsZ + TBitsY)) & ((1u << TBitsX) - 1);
		auto& a = m_tableXArr[indexX];
		uint32 indexY = (offset >> TBitsZ) & ((1u << TBitsY) - 1);
		auto& b = a->arr[indexY];
		uint32 indexZ = offset & ((1u << TBitsZ) - 1);
		return b->arr[indexZ];
	}

	void store(uint32 offset, const T& t)
	{
		if (t == T{})
		{
			erase(offset);
			return;
		}
		uint32 indexZ = offset & ((1u << TBitsZ) - 1);
		offset >>= TBitsZ;
		uint32 indexY = offset & ((1u << TBitsY) - 1);
		offset >>= TBitsY;
		uint32 indexX = offset & ((1u << TBitsX) - 1);
		if (m_tableXArr[indexX] == m_placeholderTableY)
		{
			TableY* lookupY = GenerateNewTableY();
			m_tableXArr[indexX] = lookupY;
			m_tableZOccupancyArr[indexX] = new TableZOccupancy();
			m_tableYOccupancy[indexX] = 0; // 1 active TableZ (offset by -1)
			TableZ* lookupZ = GenerateNewTableZ();
			lookupY->arr[indexY] = lookupZ;
			m_tableZOccupancyArr[indexX]->counter[indexY] = 0;
			lookupZ->arr[indexZ] = t;
			return;
		}
		TableY* lookupY = m_tableXArr[indexX];
		if (lookupY->arr[indexY] == m_placeholderTableZ)
		{
			TableZ* lookupZ = GenerateNewTableZ();
			lookupY->arr[indexY] = lookupZ;
			m_tableYOccupancy[indexX]++;
			m_tableZOccupancyArr[indexX]->counter[indexY] = 0;
			lookupZ->arr[indexZ] = t;
			return;
		}
		TableZ* lookupZ = lookupY->arr[indexY];
		if (lookupZ->arr[indexZ] == T{})
			m_tableZOccupancyArr[indexX]->counter[indexY]++;
		lookupZ->arr[indexZ] = t;
	}

	void erase(uint32 offset)
	{
		uint32 indexZ = offset & ((1u << TBitsZ) - 1);
		offset >>= TBitsZ;
		uint32 indexY = offset & ((1u << TBitsY) - 1);
		offset >>= TBitsY;
		uint32 indexX = offset & ((1u << TBitsX) - 1);
		if (m_tableXArr[indexX] == m_placeholderTableY)
			return;
		TableY* lookupY = m_tableXArr[indexX];
		if (lookupY->arr[indexY] == m_placeholderTableZ)
			return;
		TableZ* lookupZ = lookupY->arr[indexY];
		if (lookupZ->arr[indexZ] == T{})
			return;
		lookupZ->arr[indexZ] = T{};
		if (m_tableZOccupancyArr[indexX]->counter[indexY] == 0)
		{
			delete lookupZ;
			lookupY->arr[indexY] = m_placeholderTableZ;
			tZCount--;
			if (m_tableYOccupancy[indexX] == 0)
			{
				delete lookupY;
				delete m_tableZOccupancyArr[indexX];
				m_tableZOccupancyArr[indexX] = nullptr;
				m_tableXArr[indexX] = m_placeholderTableY;
				tYCount--;
			}
			else
			{
				m_tableYOccupancy[indexX]--;
			}
		}
		else
		{
			m_tableZOccupancyArr[indexX]->counter[indexY]--;
		}
	}

private:
	// generate a new Y lookup table which will initially contain only pointers to m_placeholderTableZ
	TableY* GenerateNewTableY()
	{
		TableY* tableY = new TableY();
		for (auto& itr : tableY->arr)
			itr = m_placeholderTableZ;
		tYCount++;
		return tableY;
	}

	// generate a new Z lookup table which will initially contain only default constructed T
	TableZ* GenerateNewTableZ()
	{
		TableZ* tableZ = new TableZ();
		tZCount++;
		return tableZ;
	}

	TableY* m_tableXArr[1 << TBitsX]; // x lookup
	uint8 m_tableYOccupancy[1 << TBitsX]{};
	TableZOccupancy* m_tableZOccupancyArr[1 << TBitsX]{};
	int tYCount = 0;
	int tZCount = 0;
};
