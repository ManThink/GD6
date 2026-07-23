import { createRoot } from 'react-dom/client';

import { App } from './app/App';
import './styles/tokens.css';
import './styles/app.css';

const container = document.getElementById('app');
if (!container) throw new Error('缺少应用挂载节点 #app');

createRoot(container).render(<App />);
