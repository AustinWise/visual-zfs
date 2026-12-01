import { createBrowserRouter } from 'react-router-dom';
import { AppLayout } from './components/AppLayout';
import { BlockInspectorPage } from './pages/BlockInspectorPage';
import { DatasetsPage } from './pages/DatasetsPage';
import { HomePage } from './pages/HomePage';
import { LabelsPage } from './pages/LabelsPage';
import { ObjectViewPage } from './pages/ObjectViewPage';
import { ObjsetPage } from './pages/ObjsetPage';
import { PoolOverviewPage } from './pages/PoolOverviewPage';
import { VdevTopologyPage } from './pages/VdevTopologyPage';

export const router = createBrowserRouter([
  {
    path: '/',
    element: <AppLayout />,
    children: [
      { index: true, element: <HomePage /> },
      { path: 'pools/:pool', element: <PoolOverviewPage /> },
      { path: 'pools/:pool/vdevs', element: <VdevTopologyPage /> },
      { path: 'pools/:pool/labels', element: <LabelsPage /> },
      { path: 'pools/:pool/datasets', element: <DatasetsPage /> },
      { path: 'pools/:pool/blocks', element: <BlockInspectorPage /> },
      { path: 'pools/:pool/objsets/:objsetId', element: <ObjsetPage /> },
      { path: 'pools/:pool/objsets/:objsetId/objects/:objId', element: <ObjectViewPage /> },
      { path: 'labels', element: <LabelsPage /> },
    ],
  },
]);
