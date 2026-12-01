import { useState } from 'react';
import { Link } from 'react-router-dom';
import { ArrowRight, Binary, Box, Check, Copy } from 'lucide-react';
import type { BlkptrInfo } from '../api/types';
import {
  buildBlkptrInspectUrl,
  buildObjectBlockInspectUrl,
  formatBytes,
} from '../api/client';
import { DvaLink } from './DvaLink';

interface BlkptrCardProps {
  bp: BlkptrInfo;
  poolName?: string;
  title?: string;
  objsetLink?: { pool: string; objsetId: string; label?: string };
  objectBlockRef?: {
    objsetId: string;
    objId: string;
    level?: number;
    blkid?: string;
    isSpill?: boolean;
  };
  onInspectBlock?: () => void;
}

export function BlkptrCard({
  bp,
  poolName,
  title = 'Block Pointer (blkptr_t)',
  objsetLink,
  objectBlockRef,
  onInspectBlock,
}: BlkptrCardProps) {
  const [copied, setCopied] = useState(false);

  const handleCopy = () => {
    navigator.clipboard?.writeText(bp.formatted);
    setCopied(true);
    setTimeout(() => setCopied(false), 1500);
  };

  const inspectUrl =
    poolName && !bp.is_hole
      ? objectBlockRef
        ? buildObjectBlockInspectUrl(poolName, objectBlockRef.objsetId, objectBlockRef.objId, {
            level: objectBlockRef.level ?? bp.level,
            blkid: objectBlockRef.blkid ?? '0',
            isSpill: objectBlockRef.isSpill,
          })
        : buildBlkptrInspectUrl(poolName, bp)
      : null;

  return (
    <div className="blkptr-box">
      <div
        style={{
          display: 'flex',
          alignItems: 'center',
          justifyContent: 'space-between',
          gap: 8,
          flexWrap: 'wrap',
        }}
      >
        <div style={{ display: 'flex', alignItems: 'center', gap: 8, flexWrap: 'wrap' }}>
          <Box size={15} style={{ color: 'var(--accent)' }} />
          <span style={{ fontWeight: 600, fontSize: 13 }}>{title}</span>
          <span className="badge badge-info">L{bp.level}</span>
          <span className="badge badge-purple">{bp.type_name}</span>
          <span className="badge badge-neutral">compression: {bp.compress_name}</span>
          <span className="badge badge-neutral">checksum: {bp.checksum_name}</span>
          <span className="badge badge-neutral">{bp.byteorder}</span>
          {bp.is_hole && <span className="badge badge-warning">hole</span>}
          {bp.is_embedded && <span className="badge badge-purple">embedded</span>}
          {bp.is_gang && <span className="badge badge-warning">gang</span>}
          {bp.is_encrypted && <span className="badge badge-danger">encrypted</span>}
          {bp.is_dedup && <span className="badge badge-info">dedup</span>}
        </div>
        <div style={{ display: 'flex', alignItems: 'center', gap: 6, flexWrap: 'wrap' }}>
          {!bp.is_hole && onInspectBlock && (
            <button
              type="button"
              className="btn btn-primary btn-sm"
              onClick={onInspectBlock}
            >
              <Binary size={12} />
              <span>Inspect Block</span>
            </button>
          )}
          {!bp.is_hole && !onInspectBlock && inspectUrl && (
            <Link
              to={inspectUrl}
              className="btn btn-primary btn-sm"
              style={{ textDecoration: 'none' }}
            >
              <Binary size={12} />
              <span>Inspect Block</span>
            </Link>
          )}
          {objsetLink && (
            <Link
              to={`/pools/${encodeURIComponent(objsetLink.pool)}/objsets/${encodeURIComponent(objsetLink.objsetId)}`}
              className="btn btn-primary btn-sm"
              style={{ textDecoration: 'none' }}
            >
              <span>{objsetLink.label ?? `Open Objset ${objsetLink.objsetId}`}</span>
              <ArrowRight size={12} />
            </Link>
          )}
          <button type="button" className="btn btn-sm" onClick={handleCopy}>
            {copied ? <Check size={12} /> : <Copy size={12} />}
            <span>{copied ? 'Copied' : 'Copy zdb str'}</span>
          </button>
        </div>
      </div>

      {/* DVAs */}
      {bp.dvas.length > 0 && (
        <div style={{ display: 'flex', alignItems: 'center', gap: 8, flexWrap: 'wrap' }}>
          <span
            style={{
              fontSize: 11,
              color: 'var(--text-muted)',
              textTransform: 'uppercase',
              letterSpacing: '0.05em',
            }}
          >
            DVAs:
          </span>
          {bp.dvas.map((dva, idx) => (
            <DvaLink
              key={idx}
              dva={dva}
              index={idx}
              poolName={poolName}
              bp={bp}
            />
          ))}
        </div>
      )}

      {/* Sizes, Birth, Fill, Checksum */}
      <div
        className="metric-grid"
        style={{ gridTemplateColumns: 'repeat(auto-fit, minmax(150px, 1fr))' }}
      >
        <div className="metric-card" style={{ padding: '8px 10px' }}>
          <div className="metric-label">Sizes (L / P / A)</div>
          <div className="metric-value" style={{ fontSize: 13 }}>
            {formatBytes(bp.lsize)} / {formatBytes(bp.psize)} / {formatBytes(bp.asize)}
          </div>
          <div className="metric-sub">
            {bp.lsize} / {bp.psize} / {bp.asize} B
          </div>
        </div>
        <div className="metric-card" style={{ padding: '8px 10px' }}>
          <div className="metric-label">Birth TXG (L / P)</div>
          <div className="metric-value" style={{ fontSize: 13 }}>
            {bp.logical_birth}L / {bp.physical_birth}P
          </div>
        </div>
        <div className="metric-card" style={{ padding: '8px 10px' }}>
          <div className="metric-label">Fill Count</div>
          <div className="metric-value" style={{ fontSize: 13 }}>
            {bp.fill}
          </div>
        </div>
        <div className="metric-card" style={{ padding: '8px 10px', gridColumn: 'span 2' }}>
          <div className="metric-label">Checksum</div>
          <div className="metric-value" style={{ fontSize: 12 }}>
            {bp.checksum}
          </div>
        </div>
      </div>

      {/* Raw zdb-formatted blkptr string */}
      <pre
        className="mono"
        style={{
          margin: 0,
          padding: '8px 10px',
          background: 'var(--bg-surface)',
          border: '1px solid var(--border)',
          borderRadius: 6,
          fontSize: 11.5,
          color: 'var(--text-secondary)',
          overflowX: 'auto',
          whiteSpace: 'pre-wrap',
          wordBreak: 'break-all',
        }}
      >
        {bp.formatted}
      </pre>
    </div>
  );
}
