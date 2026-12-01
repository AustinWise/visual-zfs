import { useMemo, useState } from 'react';
import { ArrowUpDown, Box, CheckCircle2, XCircle } from 'lucide-react';
import type { UberblockInfo } from '../api/types';
import { formatUtcTimestamp } from '../api/client';
import { BlkptrCard } from './BlkptrCard';

interface UberblockRingTableProps {
  uberblocks: UberblockInfo[];
  activeTxg: string;
  poolName?: string;
}

type SortKey = 'txg' | 'slot' | 'timestamp';

export function UberblockRingTable({
  uberblocks,
  activeTxg,
  poolName,
}: UberblockRingTableProps) {
  const [sortKey, setSortKey] = useState<SortKey>('txg');
  const [sortAsc, setSortAsc] = useState(false);
  const [selectedSlot, setSelectedSlot] = useState<number | null>(null);
  const [txgFilter, setTxgFilter] = useState('');

  const sorted = useMemo(() => {
    const filtered = txgFilter.trim()
      ? uberblocks.filter(
          (u) =>
            u.txg.includes(txgFilter.trim()) ||
            String(u.slot) === txgFilter.trim()
        )
      : uberblocks;

    return [...filtered].sort((a, b) => {
      let cmp = 0;
      if (sortKey === 'slot') {
        cmp = a.slot - b.slot;
      } else if (sortKey === 'txg') {
        cmp = Number(BigInt(a.txg) - BigInt(b.txg));
      } else {
        cmp = Number(BigInt(a.timestamp) - BigInt(b.timestamp));
      }
      return sortAsc ? cmp : -cmp;
    });
  }, [uberblocks, sortKey, sortAsc, txgFilter]);

  const selectedUb =
    selectedSlot !== null
      ? uberblocks.find((u) => u.slot === selectedSlot) ?? null
      : sorted.find((u) => u.txg === activeTxg) ?? sorted[0] ?? null;

  const toggleSort = (key: SortKey) => {
    if (sortKey === key) {
      setSortAsc((v) => !v);
    } else {
      setSortKey(key);
      setSortAsc(key === 'slot');
    }
  };

  return (
    <div style={{ display: 'flex', flexDirection: 'column', gap: 16 }}>
      {/* Selected Uberblock Root Blkptr Drawer */}
      {selectedUb && (
        <div
          style={{
            background: 'var(--bg-elevated)',
            border: '1px solid var(--border-strong)',
            borderRadius: 10,
            padding: 14,
            display: 'flex',
            flexDirection: 'column',
            gap: 10,
          }}
        >
          <div style={{ display: 'flex', alignItems: 'center', justifyContent: 'space-between', flexWrap: 'wrap', gap: 8 }}>
            <div style={{ display: 'flex', alignItems: 'center', gap: 8 }}>
              <span style={{ fontWeight: 700, fontSize: 14 }}>
                Uberblock Slot [{selectedUb.slot}]
              </span>
              <span className="badge badge-info">TXG {selectedUb.txg}</span>
              {selectedUb.txg === activeTxg && (
                <span className="badge badge-success">ACTIVE</span>
              )}
              <span className="mono" style={{ fontSize: 12, color: 'var(--text-secondary)' }}>
                {formatUtcTimestamp(selectedUb.timestamp)}
              </span>
            </div>
            <div className="mono" style={{ fontSize: 12, color: 'var(--text-muted)' }}>
              magic={selectedUb.magic} · guid_sum={selectedUb.guid_sum} · checkpoint_txg={selectedUb.checkpoint_txg}
            </div>
          </div>

          <BlkptrCard
            bp={selectedUb.rootbp}
            poolName={poolName}
            title={`Root Block Pointer (MOS Objset) — Slot ${selectedUb.slot} / TXG ${selectedUb.txg}`}
            objsetLink={
              poolName
                ? { pool: poolName, objsetId: '0', label: 'Explore MOS (Objset 0)' }
                : undefined
            }
          />
        </div>
      )}

      {/* Filter bar */}
      <div style={{ display: 'flex', alignItems: 'center', justifyContent: 'space-between', gap: 10, flexWrap: 'wrap' }}>
        <div style={{ fontSize: 13, color: 'var(--text-secondary)' }}>
          Showing <strong style={{ color: 'var(--text-primary)' }}>{sorted.length}</strong> valid uberblock slots
          {activeTxg !== '0' && (
            <>
              {' '}· Active TXG: <strong className="mono" style={{ color: 'var(--success)' }}>{activeTxg}</strong>
            </>
          )}
        </div>
        <input
          className="input"
          placeholder="Filter by TXG or slot…"
          value={txgFilter}
          onChange={(e) => setTxgFilter(e.target.value)}
          style={{ width: 220, padding: '5px 10px', fontSize: 12 }}
        />
      </div>

      {/* Ring Table */}
      <div className="table-wrap" style={{ maxHeight: 460, overflowY: 'auto' }}>
        <table>
          <thead>
            <tr>
              <th style={{ cursor: 'pointer' }} onClick={() => toggleSort('slot')}>
                <span style={{ display: 'inline-flex', alignItems: 'center', gap: 4 }}>
                  Slot <ArrowUpDown size={11} />
                </span>
              </th>
              <th style={{ cursor: 'pointer' }} onClick={() => toggleSort('txg')}>
                <span style={{ display: 'inline-flex', alignItems: 'center', gap: 4 }}>
                  TXG <ArrowUpDown size={11} />
                </span>
              </th>
              <th style={{ cursor: 'pointer' }} onClick={() => toggleSort('timestamp')}>
                <span style={{ display: 'inline-flex', alignItems: 'center', gap: 4 }}>
                  Timestamp (UTC) <ArrowUpDown size={11} />
                </span>
              </th>
              <th>Checksum</th>
              <th>GUID Sum</th>
              <th>Root Blkptr (MOS)</th>
            </tr>
          </thead>
          <tbody>
            {sorted.map((ub) => {
              const isActive = ub.txg === activeTxg;
              const isSelected = selectedUb?.slot === ub.slot;
              return (
                <tr
                  key={ub.slot}
                  className={isActive || isSelected ? 'row-active' : ''}
                  style={{ cursor: 'pointer' }}
                  onClick={() => setSelectedSlot(ub.slot)}
                >
                  <td className="mono" style={{ fontWeight: 600 }}>
                    [{ub.slot}]
                  </td>
                  <td className="mono">
                    <span style={{ fontWeight: 700 }}>{ub.txg}</span>
                    {isActive && (
                      <span className="badge badge-success" style={{ marginLeft: 8 }}>
                        ACTIVE
                      </span>
                    )}
                  </td>
                  <td className="mono" style={{ fontSize: 12, color: 'var(--text-secondary)' }}>
                    {formatUtcTimestamp(ub.timestamp)}
                  </td>
                  <td>
                    {ub.checksum_valid ? (
                      <span className="badge badge-success">
                        <CheckCircle2 size={11} /> OK
                      </span>
                    ) : (
                      <span className="badge badge-danger">
                        <XCircle size={11} /> BAD
                      </span>
                    )}
                  </td>
                  <td className="mono" style={{ fontSize: 12, color: 'var(--text-secondary)' }}>
                    {ub.guid_sum}
                  </td>
                  <td>
                    <button
                      type="button"
                      className="btn btn-sm"
                      onClick={(e) => {
                        e.stopPropagation();
                        setSelectedSlot(ub.slot);
                      }}
                    >
                      <Box size={12} />
                      <span className="mono">
                        {ub.rootbp.dvas[0]
                          ? `<${ub.rootbp.dvas[0].vdev}:${ub.rootbp.dvas[0].offset_hex}:${ub.rootbp.dvas[0].asize_hex}>`
                          : ub.rootbp.type_name}
                      </span>
                    </button>
                  </td>
                </tr>
              );
            })}
            {sorted.length === 0 && (
              <tr>
                <td colSpan={6} className="empty-state">
                  No valid uberblocks found in this label.
                </td>
              </tr>
            )}
          </tbody>
        </table>
      </div>
    </div>
  );
}
