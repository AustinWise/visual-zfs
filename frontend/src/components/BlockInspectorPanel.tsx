import { useState } from 'react';
import { Link } from 'react-router-dom';
import {
  AlertTriangle,
  Binary,
  CheckCircle2,
  ExternalLink,
  Layers,
  ShieldCheck,
  ShieldX,
} from 'lucide-react';
import { formatBytes } from '../api/client';
import type { BlockReadResponse } from '../api/types';
import { BlkptrCard } from './BlkptrCard';
import { HexViewer } from './HexViewer';

interface BlockInspectorPanelProps {
  pool: string;
  data: BlockReadResponse;
  onChangeViewOffset?: (nextOffset: number) => void;
  fullPageUrl?: string;
}

export function BlockInspectorPanel({
  pool,
  data,
  onChangeViewOffset,
  fullPageUrl,
}: BlockInspectorPanelProps) {
  const defaultTab: 'decompressed' | 'raw' | 'indirect' =
    data.indirect_blkptrs.length > 0
      ? 'indirect'
      : data.decompressed && data.decompressed_hex !== null
        ? 'decompressed'
        : 'raw';
  const [activeTab, setActiveTab] = useState<'decompressed' | 'raw' | 'indirect'>(
    defaultTab
  );

  const viewOffsetNum = Number(data.view_offset) || 0;
  const rawSizeNum = Number(data.raw_size) || 0;
  const decSizeNum = Number(data.decompressed_size) || 0;
  const ratio =
    data.decompressed && rawSizeNum > 0 && decSizeNum > 0
      ? (decSizeNum / rawSizeNum).toFixed(2)
      : null;

  return (
    <div style={{ display: 'flex', flexDirection: 'column', gap: 14 }}>
      {/* Top Status Bar */}
      <div
        style={{
          display: 'flex',
          alignItems: 'center',
          justifyContent: 'space-between',
          gap: 10,
          flexWrap: 'wrap',
        }}
      >
        <div style={{ display: 'flex', alignItems: 'center', gap: 8, flexWrap: 'wrap' }}>
          <Binary size={16} style={{ color: 'var(--accent)' }} />
          <span className="mono" style={{ fontWeight: 700, fontSize: 13.5 }}>
            {data.spec}
          </span>
          {data.vdev_info && (
            <span className="badge badge-neutral">
              vdev {data.vdev_info.id} ({data.vdev_info.type})
            </span>
          )}
          {data.is_hole && <span className="badge badge-warning">HOLE</span>}
          {data.is_embedded && <span className="badge badge-purple">EMBEDDED</span>}
          {data.is_encrypted && <span className="badge badge-danger">ENCRYPTED</span>}
          {data.decompressed && (
            <span className="badge badge-info">
              {data.compress_used}
              {ratio ? ` (${ratio}x)` : ''}
            </span>
          )}
        </div>

        {fullPageUrl && (
          <Link
            to={fullPageUrl}
            className="btn btn-sm"
            style={{ textDecoration: 'none' }}
          >
            <ExternalLink size={12} />
            <span>Open in Block Inspector</span>
          </Link>
        )}
      </div>

      {/* Checksum Verification Banner */}
      <div
        className={`cksum-banner ${
          data.checksum.verified === true
            ? 'cksum-ok'
            : data.checksum.verified === false
              ? 'cksum-fail'
              : 'cksum-neutral'
        }`}
      >
        <div style={{ display: 'flex', alignItems: 'center', gap: 8, flexWrap: 'wrap' }}>
          {data.checksum.verified === true ? (
            <ShieldCheck size={16} style={{ color: 'var(--success)', flexShrink: 0 }} />
          ) : data.checksum.verified === false ? (
            <ShieldX size={16} style={{ color: 'var(--danger)', flexShrink: 0 }} />
          ) : (
            <CheckCircle2 size={16} style={{ color: 'var(--text-muted)', flexShrink: 0 }} />
          )}
          <span style={{ fontWeight: 600, fontSize: 12.5 }}>
            Checksum ({data.checksum.algorithm}):
          </span>
          {data.checksum.verified === true && (
            <span className="badge badge-success">VERIFIED</span>
          )}
          {data.checksum.verified === false && (
            <span className="badge badge-danger">MISMATCH</span>
          )}
          {data.checksum.verified === null && (
            <span className="badge badge-neutral">
              {data.checksum.computed_all.length > 0 ? 'COMPUTED' : 'NOT VERIFIED'}
            </span>
          )}
          {data.checksum.error && (
            <span className="mono" style={{ fontSize: 12, color: 'var(--danger)' }}>
              {data.checksum.error}
            </span>
          )}
        </div>

        {(data.checksum.expected || data.checksum.computed) && (
          <div className="mono" style={{ fontSize: 11.5, display: 'flex', flexDirection: 'column', gap: 2 }}>
            {data.checksum.expected && (
              <div>
                <span style={{ color: 'var(--text-muted)' }}>expected: </span>
                <span>{data.checksum.expected}</span>
              </div>
            )}
            {data.checksum.computed && (
              <div>
                <span style={{ color: 'var(--text-muted)' }}>computed: </span>
                <span>{data.checksum.computed}</span>
              </div>
            )}
          </div>
        )}

        {data.checksum.computed_all.length > 0 && (
          <div className="table-wrap" style={{ marginTop: 6 }}>
            <table>
              <thead>
                <tr>
                  <th>Algorithm</th>
                  <th>Computed Checksum</th>
                </tr>
              </thead>
              <tbody>
                {data.checksum.computed_all.map((ck) => (
                  <tr key={ck.algorithm}>
                    <td className="mono" style={{ fontWeight: 600 }}>
                      {ck.algorithm}
                    </td>
                    <td className="mono" style={{ fontSize: 12 }}>
                      {ck.value}
                    </td>
                  </tr>
                ))}
              </tbody>
            </table>
          </div>
        )}
      </div>

      {/* Decompression Error Warning (if any) */}
      {data.decompress_error && (
        <div
          style={{
            display: 'flex',
            alignItems: 'center',
            gap: 8,
            padding: '10px 12px',
            borderRadius: 8,
            background: 'var(--warning-soft)',
            border: '1px solid rgba(251, 191, 36, 0.35)',
            color: 'var(--warning)',
            fontSize: 12.5,
          }}
        >
          <AlertTriangle size={15} style={{ flexShrink: 0 }} />
          <span>Decompression note: {data.decompress_error}</span>
        </div>
      )}

      {/* Sizes Summary */}
      <div className="metric-grid" style={{ gridTemplateColumns: 'repeat(auto-fit, minmax(160px, 1fr))' }}>
        <div className="metric-card" style={{ padding: '9px 12px' }}>
          <div className="metric-label">Raw On-Disk Size</div>
          <div className="metric-value" style={{ fontSize: 14 }}>
            {formatBytes(data.raw_size)}
          </div>
          <div className="metric-sub">{data.raw_size} B (psize)</div>
        </div>
        <div className="metric-card" style={{ padding: '9px 12px' }}>
          <div className="metric-label">Decompressed Size</div>
          <div className="metric-value" style={{ fontSize: 14 }}>
            {data.decompressed ? formatBytes(data.decompressed_size) : '—'}
          </div>
          <div className="metric-sub">
            {data.decompressed ? `${data.decompressed_size} B (lsize)` : 'raw only'}
          </div>
        </div>
        <div className="metric-card" style={{ padding: '9px 12px' }}>
          <div className="metric-label">Compression</div>
          <div className="metric-value" style={{ fontSize: 14 }}>
            {data.compress_used}
          </div>
          <div className="metric-sub">{ratio ? `${ratio}x ratio` : '—'}</div>
        </div>
        {data.vdev_info?.path && (
          <div className="metric-card" style={{ padding: '9px 12px', gridColumn: 'span 2' }}>
            <div className="metric-label">Vdev Path</div>
            <div className="metric-value" style={{ fontSize: 12 }}>
              {data.vdev_info.path}
            </div>
          </div>
        )}
      </div>

      {/* Data Tabs */}
      {!data.is_hole && (
        <>
          <div className="tabs">
            {data.decompressed && data.decompressed_hex !== null && (
              <button
                type="button"
                className={`tab-btn ${activeTab === 'decompressed' ? 'active' : ''}`}
                onClick={() => setActiveTab('decompressed')}
              >
                <span>Decompressed Bytes ({formatBytes(data.decompressed_size)})</span>
              </button>
            )}
            <button
              type="button"
              className={`tab-btn ${activeTab === 'raw' ? 'active' : ''}`}
              onClick={() => setActiveTab('raw')}
            >
              <span>Raw On-Disk Bytes ({formatBytes(data.raw_size)})</span>
            </button>
            {data.indirect_blkptrs.length > 0 && (
              <button
                type="button"
                className={`tab-btn ${activeTab === 'indirect' ? 'active' : ''}`}
                onClick={() => setActiveTab('indirect')}
              >
                <Layers size={13} />
                <span>Indirect Block Pointers ({data.indirect_blkptrs.length})</span>
              </button>
            )}
          </div>

          {activeTab === 'decompressed' && data.decompressed_hex !== null && (
            <HexViewer
              hex={data.decompressed_hex}
              baseOffset={viewOffsetNum}
              totalSize={decSizeNum}
              windowLen={data.view_len}
              onChangeWindowOffset={onChangeViewOffset}
              title="Decompressed / Logical Block Data"
            />
          )}

          {activeTab === 'raw' && (
            <HexViewer
              hex={data.raw_hex}
              baseOffset={viewOffsetNum}
              totalSize={rawSizeNum}
              windowLen={data.view_len}
              onChangeWindowOffset={onChangeViewOffset}
              title="Raw On-Disk Physical Block Data"
            />
          )}

          {activeTab === 'indirect' && (
            <div style={{ display: 'flex', flexDirection: 'column', gap: 10 }}>
              {data.indirect_blkptrs.map((item) => (
                <BlkptrCard
                  key={item.index}
                  bp={item.bp}
                  poolName={pool}
                  title={`Indirect Slot [${item.index}] (L${item.bp.level})`}
                />
              ))}
            </div>
          )}
        </>
      )}

      {/* Decoded blkptr_t details */}
      {data.blkptr && (
        <BlkptrCard
          bp={data.blkptr}
          poolName={pool}
          title="Decoded Block Pointer"
        />
      )}
    </div>
  );
}
