import { useMutation, useQuery, useQueryClient } from '@tanstack/react-query';
import createClient from 'openapi-fetch';
import type { paths } from './schema';
import type {
  ApiErrorBody,
  BlkptrInfo,
  BlockReadRequest,
  BlockReadResponse,
  ClosePoolResponse,
  LabelInspection,
  LogSpacemapEntriesResponse,
  MetaslabSpacemapResponse,
  ObjectBlocksResponse,
  ObjectDetailResponse,
  ObjectListResponse,
  OpenPoolRequest,
  PathResolveResponse,
  PoolDatasetsResponse,
  PoolListResponse,
  PoolLogSpacemapsResponse,
  PoolSummary,
  VdevMetaslabsResponse,
  VdevNode,
  VdevTreeResponse,
} from './types';

export const apiClient = createClient<paths>({ baseUrl: '' });

async function unwrap<T>(
  call: Promise<{ data?: T; error?: ApiErrorBody; response: Response }>
): Promise<T> {
  const { data, error, response } = await call;
  if (error !== undefined || !response.ok || data === undefined) {
    throw new Error(error?.message || `HTTP ${response.status}`);
  }
  return data;
}

export function usePools(searchDir?: string, cachefile?: string) {
  return useQuery({
    queryKey: ['pools', searchDir ?? '', cachefile ?? ''],
    queryFn: () =>
      unwrap<PoolListResponse>(
        apiClient.GET('/api/v1/pools', {
          params: {
            query: {
              search_dir: searchDir || undefined,
              cachefile: cachefile || undefined,
            },
          },
        })
      ),
  });
}

export function useOpenPool() {
  const qc = useQueryClient();
  return useMutation({
    mutationFn: (body: OpenPoolRequest) =>
      unwrap<PoolSummary>(
        apiClient.POST('/api/v1/pools', {
          body,
        })
      ),
    onSuccess: (data) => {
      qc.invalidateQueries({ queryKey: ['pools'] });
      qc.setQueryData(['pool-summary', data.name], data);
    },
  });
}

export function useClosePool() {
  const qc = useQueryClient();
  return useMutation({
    mutationFn: (pool: string) =>
      unwrap<ClosePoolResponse>(
        apiClient.DELETE('/api/v1/pools/{pool}', {
          params: { path: { pool } },
        })
      ),
    onSuccess: () => {
      qc.invalidateQueries({ queryKey: ['pools'] });
    },
  });
}

export function usePoolSummary(pool: string | undefined) {
  return useQuery({
    queryKey: ['pool-summary', pool ?? ''],
    queryFn: () =>
      unwrap<PoolSummary>(
        apiClient.GET('/api/v1/pools/{pool}/summary', {
          params: { path: { pool: pool! } },
        })
      ),
    enabled: Boolean(pool),
  });
}

export function usePoolVdevs(pool: string | undefined) {
  return useQuery({
    queryKey: ['pool-vdevs', pool ?? ''],
    queryFn: () =>
      unwrap<VdevTreeResponse>(
        apiClient.GET('/api/v1/pools/{pool}/vdevs', {
          params: { path: { pool: pool! } },
        })
      ),
    enabled: Boolean(pool),
  });
}

export function usePoolDatasets(pool: string | undefined) {
  return useQuery({
    queryKey: ['pool-datasets', pool ?? ''],
    queryFn: () =>
      unwrap<PoolDatasetsResponse>(
        apiClient.GET('/api/v1/pools/{pool}/datasets', {
          params: { path: { pool: pool! } },
        })
      ),
    enabled: Boolean(pool),
  });
}

export function useObjsetObjects(
  pool: string | undefined,
  objsetId: string | undefined,
  opts: { after?: string; limit?: number; type?: string } = {}
) {
  const trimmedType = opts.type?.trim() || undefined;

  return useQuery({
    queryKey: [
      'objset-objects',
      pool ?? '',
      objsetId ?? '',
      opts.after ?? '',
      opts.limit ?? 100,
      trimmedType ?? '',
    ],
    queryFn: () =>
      unwrap<ObjectListResponse>(
        apiClient.GET('/api/v1/pools/{pool}/objsets/{objset_id}/objects', {
          params: {
            path: { pool: pool!, objset_id: objsetId! },
            query: {
              after: opts.after || undefined,
              limit: opts.limit,
              type: trimmedType,
            },
          },
        })
      ),
    enabled: Boolean(pool && objsetId !== undefined && objsetId !== ''),
  });
}

export function useObjsetObject(
  pool: string | undefined,
  objsetId: string | undefined,
  objId: string | undefined
) {
  return useQuery({
    queryKey: ['objset-object', pool ?? '', objsetId ?? '', objId ?? ''],
    queryFn: () =>
      unwrap<ObjectDetailResponse>(
        apiClient.GET('/api/v1/pools/{pool}/objsets/{objset_id}/objects/{obj_id}', {
          params: {
            path: { pool: pool!, objset_id: objsetId!, obj_id: objId! },
          },
        })
      ),
    enabled: Boolean(pool && objsetId !== undefined && objId !== undefined),
  });
}

export function useResolvePath(
  pool: string | undefined,
  objsetId: string | undefined,
  path: string | undefined
) {
  return useQuery({
    queryKey: ['resolve-path', pool ?? '', objsetId ?? '', path ?? ''],
    queryFn: () =>
      unwrap<PathResolveResponse>(
        apiClient.GET('/api/v1/pools/{pool}/objsets/{objset_id}/resolve', {
          params: {
            path: { pool: pool!, objset_id: objsetId! },
            query: { path: path! },
          },
        })
      ),
    enabled: Boolean(pool && objsetId !== undefined && path !== undefined && path.length > 0),
    retry: false,
  });
}

export function useLabels(path: string | undefined) {
  return useQuery({
    queryKey: ['labels', path ?? ''],
    queryFn: () =>
      unwrap<LabelInspection>(
        apiClient.GET('/api/v1/labels', {
          params: {
            query: { path: path! },
          },
        })
      ),
    enabled: Boolean(path && path.trim().length > 0),
  });
}

export function useObjectBlocks(
  pool: string | undefined,
  objsetId: string | undefined,
  objId: string | undefined,
  opts: {
    level?: number;
    blkid?: string;
    offset?: number;
    limit?: number;
    includeHoles?: boolean;
    enabled?: boolean;
  } = {}
) {
  return useQuery({
    queryKey: [
      'object-blocks',
      pool ?? '',
      objsetId ?? '',
      objId ?? '',
      opts.level ?? 'root',
      opts.blkid ?? '0',
      opts.offset ?? 0,
      opts.limit ?? 256,
      Boolean(opts.includeHoles),
    ],
    queryFn: () =>
      unwrap<ObjectBlocksResponse>(
        apiClient.GET('/api/v1/pools/{pool}/objsets/{objset_id}/objects/{obj_id}/blocks', {
          params: {
            path: { pool: pool!, objset_id: objsetId!, obj_id: objId! },
            query: {
              level: opts.level,
              blkid: opts.blkid,
              offset: opts.offset !== undefined && opts.offset > 0 ? opts.offset : undefined,
              limit: opts.limit,
              include_holes: opts.includeHoles ? true : undefined,
            },
          },
        })
      ),
    enabled:
      (opts.enabled ?? true) &&
      Boolean(pool && objsetId !== undefined && objId !== undefined),
  });
}

export function useBlockRead(
  pool: string | undefined,
  req: BlockReadRequest | null
) {
  return useQuery({
    queryKey: ['block-read', pool ?? '', req],
    queryFn: () =>
      unwrap<BlockReadResponse>(
        apiClient.POST('/api/v1/pools/{pool}/blocks/read', {
          params: { path: { pool: pool! } },
          body: req!,
        })
      ),
    enabled: Boolean(pool && req),
    retry: false,
  });
}

export interface SpacemapQueryOpts {
  offset?: number;
  limit?: number;
  op?: 'all' | 'alloc' | 'free';
  txg?: string;
  minTxg?: string;
  maxTxg?: string;
  includeRangeTree?: boolean;
  vdevId?: string;
  metaslabId?: string;
  onlyValid?: boolean;
  enabled?: boolean;
}

export function useVdevMetaslabs(
  pool: string | undefined,
  vdevId: string | undefined
) {
  return useQuery({
    queryKey: ['vdev-metaslabs', pool ?? '', vdevId ?? ''],
    queryFn: () =>
      unwrap<VdevMetaslabsResponse>(
        apiClient.GET('/api/v1/pools/{pool}/vdevs/{vdev_id}/metaslabs', {
          params: { path: { pool: pool!, vdev_id: vdevId! } },
        })
      ),
    enabled: Boolean(pool && vdevId !== undefined && vdevId !== ''),
  });
}

export function useMetaslabSpacemap(
  pool: string | undefined,
  vdevId: string | undefined,
  msId: string | undefined,
  opts: SpacemapQueryOpts = {}
) {
  return useQuery({
    queryKey: [
      'metaslab-spacemap',
      pool ?? '',
      vdevId ?? '',
      msId ?? '',
      opts.offset ?? 0,
      opts.limit ?? 200,
      opts.op ?? 'all',
      opts.txg ?? '',
      opts.minTxg ?? '',
      opts.maxTxg ?? '',
      opts.includeRangeTree ?? true,
    ],
    queryFn: () =>
      unwrap<MetaslabSpacemapResponse>(
        apiClient.GET('/api/v1/pools/{pool}/vdevs/{vdev_id}/metaslabs/{ms_id}/spacemap', {
          params: {
            path: { pool: pool!, vdev_id: vdevId!, ms_id: msId! },
            query: {
              offset: opts.offset !== undefined && opts.offset > 0 ? opts.offset : undefined,
              limit: opts.limit,
              op: opts.op && opts.op !== 'all' ? opts.op : undefined,
              txg: opts.txg?.trim() || undefined,
              min_txg: opts.minTxg?.trim() || undefined,
              max_txg: opts.maxTxg?.trim() || undefined,
              include_range_tree: opts.includeRangeTree,
            },
          },
        })
      ),
    enabled:
      (opts.enabled ?? true) &&
      Boolean(pool && vdevId !== undefined && vdevId !== '' && msId !== undefined && msId !== ''),
  });
}

export function usePoolLogSpacemaps(pool: string | undefined) {
  return useQuery({
    queryKey: ['pool-log-spacemaps', pool ?? ''],
    queryFn: () =>
      unwrap<PoolLogSpacemapsResponse>(
        apiClient.GET('/api/v1/pools/{pool}/log-spacemaps', {
          params: { path: { pool: pool! } },
        })
      ),
    enabled: Boolean(pool),
  });
}

export function useLogSpacemapEntries(
  pool: string | undefined,
  smObj: string | undefined,
  opts: SpacemapQueryOpts = {}
) {
  return useQuery({
    queryKey: [
      'log-spacemap-entries',
      pool ?? '',
      smObj ?? '',
      opts.offset ?? 0,
      opts.limit ?? 200,
      opts.op ?? 'all',
      opts.txg ?? '',
      opts.minTxg ?? '',
      opts.maxTxg ?? '',
      opts.vdevId ?? '',
      opts.metaslabId ?? '',
      Boolean(opts.onlyValid),
    ],
    queryFn: () =>
      unwrap<LogSpacemapEntriesResponse>(
        apiClient.GET('/api/v1/pools/{pool}/log-spacemaps/{sm_obj}', {
          params: {
            path: { pool: pool!, sm_obj: smObj! },
            query: {
              offset: opts.offset !== undefined && opts.offset > 0 ? opts.offset : undefined,
              limit: opts.limit,
              op: opts.op && opts.op !== 'all' ? opts.op : undefined,
              txg: opts.txg?.trim() || undefined,
              min_txg: opts.minTxg?.trim() || undefined,
              max_txg: opts.maxTxg?.trim() || undefined,
              vdev_id: opts.vdevId?.trim() || undefined,
              metaslab_id: opts.metaslabId?.trim() || undefined,
              only_valid: opts.onlyValid ? true : undefined,
            },
          },
        })
      ),
    enabled: (opts.enabled ?? true) && Boolean(pool && smObj !== undefined && smObj !== ''),
  });
}

export function buildBlkptrInspectUrl(pool: string, bp: BlkptrInfo): string | null {
  if (bp.is_hole || bp.is_embedded || bp.dvas.length === 0) return null;
  const dva = bp.dvas[0];
  const params = new URLSearchParams();
  params.set('vdev', dva.vdev);
  params.set('offset', dva.offset_hex);
  params.set('psize', bp.psize);
  params.set('lsize', bp.lsize);
  params.set('compress', String(bp.compress_id));
  params.set('checksum', String(bp.checksum_id));
  params.set('expected', bp.checksum);
  params.set('byteorder', bp.byteorder);
  if (bp.is_gang) params.set('gang', '1');
  params.set('decompress', '1');
  params.set('verify', '1');
  if (bp.level > 0) params.set('indirect', '1');
  return `/pools/${encodeURIComponent(pool)}/blocks?${params.toString()}`;
}

export function buildObjectBlockInspectUrl(
  pool: string,
  objsetId: string,
  objId: string,
  opts: { level?: number; blkid?: string; isSpill?: boolean } = {}
): string {
  const params = new URLSearchParams();
  params.set('objset', objsetId);
  params.set('obj', objId);
  if (opts.isSpill) {
    params.set('spill', '1');
  } else {
    params.set('level', String(opts.level ?? 0));
    params.set('blkid', opts.blkid ?? '0');
  }
  return `/pools/${encodeURIComponent(pool)}/blocks?${params.toString()}`;
}

export function formatBytes(value: string | number): string {
  const n = typeof value === 'string' ? Number(value) : value;
  if (!Number.isFinite(n) || n < 0) return String(value);
  if (n < 1024) return `${n} B`;
  const units = ['KiB', 'MiB', 'GiB', 'TiB', 'PiB'];
  let v = n / 1024;
  let i = 0;
  while (v >= 1024 && i < units.length - 1) {
    v /= 1024;
    i++;
  }
  return `${v.toFixed(v >= 100 ? 0 : v >= 10 ? 1 : 2)} ${units[i]}`;
}

export function formatUtcTimestamp(epochSec: string): string {
  const n = Number(epochSec);
  if (!Number.isFinite(n) || n <= 0) return '—';
  return new Date(n * 1000).toISOString().replace('T', ' ').replace('.000Z', ' UTC');
}

export function collectLeafVdevs(tree: VdevTreeResponse | undefined): VdevNode[] {
  if (!tree) return [];
  const leaves: VdevNode[] = [];
  const walk = (node: VdevNode) => {
    if (node.is_leaf && node.path) {
      leaves.push(node);
    }
    for (const child of node.children) {
      walk(child);
    }
  };
  if (tree.root) walk(tree.root);
  for (const s of tree.spares) walk(s);
  for (const c of tree.l2cache) walk(c);
  return leaves;
}
