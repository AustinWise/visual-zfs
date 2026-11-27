import { createBrowserRouter } from 'react-router-dom';
import { AppLayout } from './components/AppLayout';
import { HomePage } from './pages/HomePage';
import { LabelsPage } from './pages/LabelsPage';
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
      { path: 'labels', element: <LabelsPage /> },
    ],
  },
]);
